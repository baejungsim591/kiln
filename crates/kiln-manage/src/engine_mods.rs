//! Mods made for other engines, managed like Kiln mods (docs/kiln/engines.md "Managing every engine's mods"):
//!
//! - [`builtin_loaders`]: the Library importers of every engine kind (EML, ShroudForge, SET, Greeneye, Flame,
//!   Shroudtopia, Enshwick, shroudlink, Ember). Each copies the mod into a content-addressed library folder
//!   (`library::commit_folder`). The launcher only moves files: no engine code (EML's GPL crates included) is linked or
//!   run here. Ember's mods are held and synced like the others but don't run yet: Ember has published no mod ABI, so
//!   kiln-ember only finds and reports them (docs/kiln/engines/ember.md).
//! - Enshwick's plugin copies a profile's Enshwick mods into `<game>/mods/<id>/` itself (with its own receipts), so the
//!   profile names the library folder; shroudlink and Ember read the library folder in place.
//! - [`place`]: ShroudForge and SET read their mods only from their own folder in the game. Profile activation copies
//!   the profile's mods of those kinds there (a `.kiln-library.json` marker says the copy is Kiln's), keeps copies
//!   that are current, and never touches folders the player put there.
//! - Settings per format ([`settings`], [`set_setting`]): ShroudForge's `extended.mod.json` settings (on the copy in
//!   SF's mods folder) and Shroudtopia's `shroudtopia.json` (in the profile's config folder). EMF's ini is `config`'s.
//! - [`status`]: the plugins' state files (`kiln/state/<engine>.json`) for the Play and Logs pages.
//! - [`eml_backup`]: read-only shared archive differences. [`eml_restore_vanilla`] refuses legacy direct restores;
//!   only the separate archive writer can verify ownership and safely hand off loader state.

use crate::engines::{ImportCtx, Loader};
use crate::library::{DetectKind, ImportRecord, Skipped};
use crate::manifest::{Clients, ModKind, Side};
use crate::paths::DataDirs;
use crate::sfi_routing::Route;
#[cfg(feature = "sfi-scan")]
use crate::sfi_routing::Legacy;
use crate::util::io_at;
use crate::winpath::same_folder;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::path::{Path, PathBuf};

/// The marker file in a copy [`place`] made: `{format, kind, id, version, hash}`.
pub const MARKER: &str = ".kiln-library.json";
/// SET's mods folder, relative to the game.
pub const SET_MODS: &str = "shrouded_engine_tweaks/mods";
/// Where [`place`] keeps the files a mod wrote into its placed folder while the mod is not placed (switched off, gone
/// from the profile, or a file the new version ships itself): `<game>/kiln/kept-mod-files/<kind>/<id>/`, relative to
/// the game. The next placement of the same kind and id puts them back.
pub const KEPT_MOD_FILES: &str = "kiln/kept-mod-files";

/// The settings files an engine documents that its mods write into their own folder at run time. A placed copy whose
/// file of this name differs from the library's is still Kiln's copy: the changed file is the player's and is carried
/// over like any file the mod added. Names are top-level files of the mod folder, case ignored.
/// SET 0.2.0: `Settings.define` saves `settings.json` (kiln-set's `modsettings`; `.tmp`/`.bad` are new files anyway).
/// ShroudForge keeps its switch and settings in `extended.mod.json`, which [`placement_files`] compares without them.
/// EML mods (e.g. Auto Loot Plus) use `config.txt` and `config.ini`; their code and `native-plugin.ini` are not settings.
/// EMF, Greeneye, Flame and Shroudtopia document none (files their mods add are kept all the same).
pub fn settings_files(kind: ModKind) -> &'static [&'static str] {
    match kind {
        ModKind::Eml => &["config.txt", "config.ini"],
        ModKind::Set => &["settings.json"],
        _ => &[],
    }
}

fn is_settings_file(kind: ModKind, rel: &str) -> bool {
    settings_files(kind).iter().any(|s| s.eq_ignore_ascii_case(rel))
}

/// shroudlink's mods folder, relative to the game (its DLLs directly, and Kiln's synced folders one level down).
pub const SHROUDLINK_MODS: &str = "shroudlink_mods";
/// Greeneye Loader's mods folder, relative to the game. Greeneye mods always run from Kiln's copy there
/// ([`game_path_of`]): Greeneye's API gives a mod its folder as `...\greeneye\<id>\`, and mods keep their settings,
/// logs and per-world data in it (The Worst Map Mod: minimap_config.ini, looted_chests.ini, unlock_map_markers.log). A
/// content-addressed Library entry is neither where players and mod authors look for those files nor a place that
/// survives the next version.
pub const GREENEYE_MODS: &str = "greeneye";
/// Where a Flame mod reads its own files, relative to the game: `<game>\mods\<id>\`, whatever folder its DLL was loaded
/// from (Creative Mode 3.2.0 run by kiln-flame from the Library logs "Mod directory: ...\Enshrouded\mods\creative" and
/// looks for `sigs\<build key>.json` and `symbols\` there). Flame mods always run from Kiln's copy there
/// ([`game_path_of`]), and write their logs, notice and settings into it.
pub const FLAME_MODS: &str = "mods";

/// The game folder a kind's mods always run from, as Kiln's copy `<folder>/<library id>/` ([`place`]), with or without
/// that engine's own loader: Greeneye ([`GREENEYE_MODS`]) and Flame ([`FLAME_MODS`]). None for the other kinds.
pub fn run_folder(kind: ModKind) -> Option<&'static str> {
    match kind {
        ModKind::Greeneye => Some(GREENEYE_MODS),
        ModKind::Flame => Some(FLAME_MODS),
        // packages for Enshrouded ModLoader: kiln-dllmod and that loader both read <game>/Mods/EnshroudedModLoader
        ModKind::Dllmod => Some(crate::dllmod::RUN_FOLDER),
        _ => None,
    }
}
/// Enshrouded ModLoader's own folder in [`crate::dllmod::RUN_FOLDER`] (0.6.15: per-world profiles and settings): never a
/// package's Library id, so Kiln never places a copy there.
pub const DLLMOD_WORLDS: &str = "worlds";
/// Ember's mods folder, relative to the server: `ember/mods/<mod>/`, one library each.
pub const EMBER_MODS: &str = "ember/mods";
/// Enshwick's loader keeps its own files in `<game>/mods/enshwick/`: no mod may take that folder name.
pub const ENSHWICK_LOADER_FOLDER: &str = "enshwick";

/// The kinds with a Library importer: every engine kind (EMF's mods are Kiln's own `emf` kind).
pub const IMPORTED: [ModKind; 11] = [ModKind::Eml, ModKind::Xhl, ModKind::ShroudForge, ModKind::Set, ModKind::Greeneye, ModKind::Flame,
    ModKind::Shroudtopia, ModKind::Enshwick, ModKind::Shroudlink, ModKind::Ember, ModKind::Dllmod];

/// Kinds whose mods Kiln holds but cannot run yet (Ember: no published mod ABI). The launcher says so.
pub fn runs_yet(kind: ModKind) -> bool {
    kind != ModKind::Ember
}

/// The plugin that runs a kind ("kiln-eml"), for logs and the launcher.
pub fn plugin_of(kind: ModKind) -> Option<&'static str> {
    Some(match kind {
        ModKind::Emf => "kiln-emf",
        ModKind::Eml => "kiln-eml",
        ModKind::ShroudForge => "kiln-shroudforge",
        ModKind::Set => "kiln-set",
        ModKind::Greeneye => "kiln-greeneye",
        ModKind::Flame => "kiln-flame",
        ModKind::Shroudtopia => "kiln-shroudtopia",
        ModKind::Enshwick => "kiln-enshwick",
        ModKind::Shroudlink => "kiln-shroudlink",
        ModKind::Ember => "kiln-ember",
        ModKind::Dllmod => "kiln-dllmod",
        _ => return None,
    })
}

/// engines::builtin_loaders: one importer per engine kind Kiln runs.
pub fn builtin_loaders(m: &mut HashMap<DetectKind, Loader>) {
    for k in IMPORTED {
        m.insert(k.detect_kind(), Loader { name: plugin_of(k).unwrap_or("kiln"), import: import_engine_mod });
    }
}

// ---- import ----

/// Where a kind's mod runs and what joining players need, when its files don't say (`side`/`clients` in mod.json win).
pub fn default_side(kind: ModKind) -> (Side, Clients) {
    match kind {
        // data patches and new content: both sides must have the same data. Enshwick: a mod's side is "both" unless it
        // says "server" (pack.toml; a DLL's is compiled in), and its join check refuses players without a "both" mod.
        ModKind::Eml | ModKind::Xhl | ModKind::ShroudForge | ModKind::Flame | ModKind::Enshwick => (Side::Both, Clients::Mod),
        // Greeneye; Enshrouded ModLoader's packages are made for the game client (solo; its format has no server side)
        ModKind::Greeneye | ModKind::Dllmod => (Side::Client, Clients::None),
        // server frameworks: shroudlink's mods run in its server core (players use its client addon), Ember is for
        // dedicated servers only
        ModKind::Shroudlink | ModKind::Ember => (Side::Server, Clients::None),
        _ => (Side::Both, Clients::None),
    }
}

fn read_json(p: &Path) -> Option<serde_json::Value> {
    crate::jsonc::parse(crate::manifest::read_text(p).ok()?.trim_start_matches('\u{feff}')).ok()
}

// Detection owns framework precedence: an ancillary pack.toml must not replace a
// Flame, ShroudForge, Kiln or native manifest selected before Enshwick's pack rule.
fn is_enshwick_pack(folder: &Path) -> bool {
    folder.join("pack.toml").is_file()
        && crate::library::detect(folder).is_ok_and(|d| d.kind == DetectKind::Enshwick)
}

/// The manifest an engine's mod folder has (mod.json, flame.json, shroudtopia.json, Enshwick's pack.toml), as JSON.
pub fn manifest_json(folder: &Path) -> Option<serde_json::Value> {
    if is_enshwick_pack(folder) { return crate::engines::pack_toml(folder); }
    ["mod.json", "flame.json", "shroudtopia.json"].iter().find_map(|f| read_json(&folder.join(f)))
}

fn side_of(kind: ModKind, folder: &Path) -> (Side, Clients) {
    let (mut side, mut clients) = default_side(kind);
    if matches!(kind, ModKind::Shroudlink | ModKind::Ember | ModKind::Dllmod) {
        return (side, clients); // server-only engines, and dllmod's client-only packages: their files say nothing else
    }
    if kind == ModKind::Enshwick {
        // Only Enshwick's own pack controls its join requirements. An unrelated mod.json
        // must not turn a both-side pack into a server-only advertisement.
        return crate::engines::pack_toml(folder).and_then(|m| m.get("side").and_then(|s| s.as_str()).map(str::to_owned))
            .filter(|s| s == "server").map_or((side, clients), |_| (Side::Server, Clients::None));
    }
    if kind == ModKind::ShroudForge
        && let Ok(m) = crate::shroudforge::read_mod(folder)
    {
        let c = m.targets.iter().any(|t| t == "client");
        let s = m.targets.iter().any(|t| t == "server");
        side = match (c, s) {
            (true, false) => Side::Client,
            (false, true) => Side::Server,
            _ => Side::Both,
        };
        if side == Side::Server {
            clients = Clients::None;
        }
    }
    if let Some(v) = read_json(&folder.join("mod.json")) {
        match v.get("side").and_then(|s| s.as_str()) {
            Some("client") => side = Side::Client,
            Some("server") => side = Side::Server,
            Some("both") => side = Side::Both,
            _ => {}
        }
        match v.get("clients").and_then(|s| s.as_str()) {
            Some("none") => clients = Clients::None,
            Some("kiln") => clients = Clients::Kiln,
            Some("mod") => clients = Clients::Mod,
            _ => {}
        }
    }
    (side, clients)
}

/// The minimal manifest a DLL-only release needs, whether the DLL was dropped alone or in an asset folder.
fn write_dll_manifest(kind: ModKind, folder: &Path, id: &str, version: &str, file: &str) -> Result<u64> {
    let generated = match kind {
        ModKind::Greeneye => Some(("mod.json", serde_json::json!({ "id": id, "name": file, "version": version, "dll": file, "side": "client",
            "description": format!("Generated by Kiln from {file}") }))),
        ModKind::Flame => Some(("flame.json", serde_json::json!({ "dll": file }))),
        // kiln-shroudtopia's folder scan (servers, drop-ins) takes folders with a mod.json.
        ModKind::Shroudtopia => Some(("mod.json", serde_json::json!({ "id": id, "name": file, "version": version,
            "description": format!("Generated by Kiln from {file}") }))),
        // Enshwick's and shroudlink's manifests are compiled into the DLL (enshwick_mod_query, shroudlink_mod_v2), and
        // Ember's mods have none: the DLL alone in its folder is the mod
        _ => None,
    };
    let Some((name, value)) = generated else { return Ok(0); };
    let mut body = serde_json::to_string_pretty(&value)?;
    body.push('\n');
    std::fs::write(folder.join(name), &body).map_err(io_at(folder, "writing"))?;
    Ok(body.len() as u64)
}

/// The first DLL directly in `dir` that is a mod DLL of `kind` (by its exports).
fn dll_of(dir: &Path, kind: ModKind) -> Result<Option<PathBuf>> {
    let mut files = Vec::new();
    for e in std::fs::read_dir(dir).map_err(io_at(dir, "reading"))? {
        let e = e?;
        if e.file_type()?.is_file() && e.path().extension().is_some_and(|x| x.eq_ignore_ascii_case("dll")) {
            files.push(e.path());
        }
    }
    files.sort();
    Ok(files.into_iter().find(|p| crate::library::detect(p).is_ok_and(|d| ModKind::of_detect(d.kind) == Some(kind))))
}

/// Enshwick's Windows folder rule, in addition to Kiln's ASCII identity rule.
fn safe_enshwick_id(id: &str) -> bool {
    let stem = id.split('.').next().unwrap_or_default();
    let device = matches!(stem, "con" | "prn" | "aux" | "nul")
        || (stem.len() == 4 && (stem.starts_with("com") || stem.starts_with("lpt"))
            && matches!(stem.as_bytes()[3], b'1'..=b'9'));
    crate::manifest::is_mod_id(id) && !id.chars().any(char::is_control)
        && !id.ends_with('.') && !device && !id.eq_ignore_ascii_case(ENSHWICK_LOADER_FOLDER)
}

/// The Kiln id an engine mod gets in the Library, from the id its own manifest gives (`manifest_id`).
///
/// Engine manifests have no id rule of Kiln's: real ids are `HoardersHelper`, `Less Dense Shroud Fog`, `antisocialian's
/// tweaks`. (Enshwick keeps the strict id: it copies its mods into a folder named by it. ShroudForge's packages are
/// placed under the Library id: ShroudForge finds them by their mod.json id.) A valid Kiln id is kept; any other becomes its slug ([`crate::library::id_from_name`]). The mod's files
/// are never changed: the plugin reads the manifest's own id. Two different manifest ids never share a library id:
/// when the slug belongs to another manifest id already (`Ember` and `ember`, `a b` and `a-b`), a short hash of the
/// manifest id is added. Returns the library id.
fn library_id_for(dirs: &DataDirs, kind: ModKind, manifest_id: &str) -> String {
    let base = if crate::manifest::is_mod_id(manifest_id) { manifest_id.to_string() } else { crate::library::id_from_name(manifest_id) };
    let mut candidate = base.clone();
    for round in 0u32.. {
        match crate::library::id_holder(dirs, kind, &candidate) {
            None => return candidate,
            Some(holder) if holder == manifest_id => return candidate,
            Some(_) => {
                let h = crate::hash::sha256_hex(format!("{manifest_id}\n{round}").as_bytes());
                // at most 64 characters in all: `<slug>-<6 hex digits>`
                let keep: String = base.chars().take(57).collect();
                candidate = format!("{}-{}", keep.trim_end_matches(['-', '.', '_']), &h[..6]);
            }
        }
    }
    unreachable!()
}

/// The Library version of an engine mod whose manifest gives `version` (empty: none).
pub(crate) fn engine_version(version: &str) -> String {
    if let Ok(parsed) = crate::semver::SemVersion::parse(version) {
        parsed.to_string()
    } else if version.is_empty() {
        "0.0.0".to_string()
    } else {
        // A digit-only slug such as "001" is not a valid SemVer prerelease identifier by itself.
        crate::library::fallback_version(version)
    }
}

/// The importer of every engine kind: the folder (or the lone mod DLL, wrapped into a folder with the manifest its
/// engine needs) goes into `library/<kind>/<id>/<version>+<hash8>/`. The id is a Kiln id made from the manifest's
/// ([`library_id_for`]); the manifest's own id stays in the import record (`manifestId`).
pub fn import_engine_mod(ctx: &mut ImportCtx) -> Result<()> {
    let d = ctx.detected;
    let skip = |report: &mut crate::library::ImportReport, why: String| {
        report.skipped.push(Skipped { path: d.path.clone(), reason: why });
        Ok(())
    };
    let Some(kind) = ModKind::of_detect(d.kind).filter(|k| k.is_engine()) else {
        return skip(ctx.report, d.reason.clone());
    };
    let src = ctx.src;
    // Library importers are also called directly (outside the drop/Deck flow). Validate before reading a
    // manifest or DLL, including hidden links which are not part of kdh1 but are still unsafe imports.
    crate::quick::validate_import_path(src)?;
    let mut id = d.id.clone().unwrap_or_default();
    let mut version = d.version.clone().unwrap_or_default();
    let mut name = d.name.clone();
    if kind == ModKind::ShroudForge && src.is_dir() {
        match crate::shroudforge::read_mod(src) {
            Ok(m) => {
                id = m.id;
                version = m.version;
                name = Some(m.name);
            }
            Err(e) => return skip(ctx.report, format!("not a ShroudForge package Kiln can run: {}", e.message)),
        }
    }
    if id.is_empty() && d.id.is_none() {
        id = crate::library::id_from_name(name.as_deref().unwrap_or_default());
    }
    if id.is_empty() || id.chars().any(char::is_control) || id.chars().count() > 256 {
        return skip(ctx.report, "its manifest gives no usable id (empty, with control characters, or longer than 256): ask the author for a fixed version".into());
    }
    let manifest_id = id;
    if kind == ModKind::ShroudForge && !crate::shroudforge::is_package_id(&manifest_id) {
        // ShroudForge finds a package by its mod.json id (the folder name does not matter to it), so Kiln places it
        // under its Library id; an id ShroudForge's own rule refuses would never load
        return skip(ctx.report, format!("the package id {manifest_id:?} is not a valid ShroudForge package id (ASCII letters, digits, . _ -, at most 80): ShroudForge would not load it, so the author has to change it"));
    }
    if kind == ModKind::Enshwick {
        // Enshwick copies a mod into <game>/mods/<id>/ itself and holds its authors to one id shape: no renaming here.
        if !crate::manifest::is_mod_id(&manifest_id) {
            return skip(ctx.report, format!("the pack id {manifest_id:?} is not a valid mod id: Enshwick packs use lower case letters, digits, . _ - (at most 64)"));
        }
        if manifest_id.eq_ignore_ascii_case(ENSHWICK_LOADER_FOLDER) {
            // kiln-enshwick copies the mod into <game>/mods/<id>/, and mods/enshwick/ is the loader's own folder
            return skip(ctx.report, "the id \"enshwick\" is Enshwick's own loader folder, not a mod".into());
        }
        if !safe_enshwick_id(&manifest_id) {
            return skip(ctx.report, format!("the pack id {manifest_id:?} is not a safe Windows folder name"));
        }
        if src.is_dir() && src.join("pack.toml").is_file() && crate::engines::pack_toml(src).is_none() {
            return skip(ctx.report, "its pack.toml is invalid or uses metadata Kiln can't read".into());
        }
    }
    if kind == ModKind::Dllmod && manifest_id.eq_ignore_ascii_case(DLLMOD_WORLDS) {
        // Kiln places a package in Mods/EnshroudedModLoader/<id>/, and worlds/ there is Enshrouded ModLoader's own folder
        // (its per-world profiles and settings, 0.6.15): never a package of Kiln's
        return skip(ctx.report, "a package named \"worlds\" would go into Enshrouded ModLoader's own folder of per-world profiles and settings (Mods/EnshroudedModLoader/worlds): rename the package folder".into());
    }
    if kind == ModKind::Xhl && (!src.is_dir() || !is_game_folder_name(&manifest_id)) {
        return skip(ctx.report, "add the original XHL-Core plugin folder with its native-plugin.ini, using a safe Windows folder name".into());
    }
    let xhl_folder = (kind == ModKind::Xhl).then(|| manifest_id.clone());
    let id = library_id_for(ctx.dirs, kind, &manifest_id);
    let manifest_id = (manifest_id != id).then_some(manifest_id);
    let version = engine_version(&version);
    let staging = ctx.dirs.library();
    std::fs::create_dir_all(&staging).map_err(io_at(&staging, "creating"))?;
    let tmp = crate::library::TempDir::new(&staging, "import")?;
    let work = tmp.path().join("m");
    let size = if src.is_dir() {
        let mut size = crate::library::copy_mod_tree(src, &work)?;
        if crate::hash::dirhash(&work)? != crate::hash::dirhash(src)? {
            return Err(Error::new(ErrorCode::HashMismatch, format!("{}: changed while it was imported", src.display())));
        }
        // a log the mod wrote where it ran (Item Skill Descriptions' item-skill-text.log) is no part of the mod: left out,
        // so a rewrite is the mod's new output (library::own_output), not a change of an imported file. A pack's or
        // modpack's copy keeps its logs: the kdh1 it names counted them.
        if !crate::library::importing_exact() && ctx.from.kind != "modpack" {
            size -= leave_out_logs(&work)?;
        }
        // what each plugin needs to find the mod in the folder, checked on the copy that is committed
        let found = match kind {
            ModKind::Enshwick => {
                if work.join("pack.toml").is_file() {
                    crate::engines::pack_toml(&work).is_some_and(|m| {
                        m.get("id").and_then(|v| v.as_str()).map(str::to_owned)
                            .or_else(|| src.file_name().and_then(|n| n.to_str()).map(crate::library::id_from_name)) == d.id
                            && m.get("version").and_then(|v| v.as_str()).map(str::to_owned) == d.version
                    })
                } else { dll_of(&work, kind)?.is_some() }
            },
            ModKind::Shroudlink => dll_of(&work, kind)?.is_some(),
            // what kiln-dllmod reads: every package's manifest and exports, checked on the copy that is committed
            ModKind::Dllmod => match crate::dllmod::read_folder(&work) {
                Ok(_) => true,
                Err(e) => return skip(ctx.report, format!("a package for Enshrouded ModLoader that Kiln cannot run: {e}")),
            },
            ModKind::Ember => crate::engines::ember_library(&work).is_some(),
            // XHL's own mod.json (since 2026-11) only names the mod; an EML part (src/mod.lua) makes it an EML mod
            ModKind::Xhl => has_xhl_plugin_ini(&work) && !work.join("src").join("mod.lua").exists(),
            _ => true,
        };
        if !found {
            let why = match kind {
                ModKind::Ember => "an Ember mod folder holds exactly one library (.dll), and no other engine's mod DLL",
                ModKind::Xhl => "the XHL companion must retain native-plugin.ini and must not be an EML package (src/mod.lua)",
                ModKind::Enshwick => "invalid, unsupported or changed pack.toml, or no Enshwick mod DLL",
                _ => "no DLL exporting shroudlink_mod_v2 or shroudlink_mod_v1",
            };
            return skip(ctx.report, why.to_string());
        }
        let required = match kind {
            ModKind::Greeneye | ModKind::Shroudtopia => Some("mod.json"),
            ModKind::Flame => Some("flame.json"),
            _ => None,
        };
        if required.is_some_and(|m| !work.join(m).is_file()) {
            let dll = dll_of(&work, kind)?.ok_or_else(|| Error::invalid(format!("no {} mod DLL in it", kind.label())))?;
            let file = dll.file_name().and_then(|n| n.to_str()).ok_or_else(|| Error::invalid("DLL name must be UTF-8"))?;
            size += write_dll_manifest(kind, &work, &id, &version, file)?;
        }
        size
    } else {
        if kind == ModKind::Ember {
            // nothing in a lone DLL says it is Ember's; detection only names folders in ember/mods/
            return skip(ctx.report, "add the Ember mod's folder (ember/mods/<mod>/), not the DLL alone".into());
        }
        std::fs::create_dir_all(&work).map_err(io_at(&work, "creating"))?;
        let file = src.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "mod.dll".into());
        let mut size = std::fs::copy(src, work.join(&file)).map_err(io_at(src, "copying"))?;
        if kind == ModKind::Dllmod {
            // a package is the DLL and its manifest: both go into the folder
            let manifest = crate::dllmod::manifest_path(src);
            let to = crate::dllmod::manifest_path(&work.join(&file));
            size += std::fs::copy(&manifest, &to).map_err(io_at(&manifest, "copying"))?;
            if let Err(e) = crate::dllmod::read_folder(&work) {
                return skip(ctx.report, format!("a package for Enshrouded ModLoader that Kiln cannot run: {e}"));
            }
        }
        size + write_dll_manifest(kind, &work, &id, &version, &file)?
    };
    let hash = crate::hash::dirhash(&work)?;
    let (side, clients) = side_of(kind, &work);
    let game_folder = if let Some(folder) = xhl_folder {
        Some((folder, "requires XHL-Core: only that separately installed host runs it; Kiln never loads this plugin DLL itself".into()))
    } else if kind == ModKind::Eml && src.is_dir() { eml_game_folder(src) } else { None };
    if let Some((folder, why)) = &game_folder {
        let shown = name.clone().unwrap_or_else(|| folder.clone());
        ctx.report.note(&d.path, format!("{shown}: {why}, so Kiln copies it into the game's mods\\{folder} folder while a profile with it is active"));
    }
    // a modified EML loader beside the mod in its package (Holster Toggle's dbghelp.dll): the mod's Lua runs under Kiln,
    // the loader's own code does not; the record says so for the launcher's row and kiln-eml's log (profile emlPartial)
    let loader_part = if kind == ModKind::Eml && src.is_dir() {
        eml_companion_loader(src).map(|(file, what)| crate::engines::eml_partial_note(&file, &what))
    } else { None };
    let rec = ImportRecord {
        content_hash: None,
        format: 1,
        kind,
        id,
        version,
        hash,
        imported: crate::util::now_rfc3339(),
        source: Some(ctx.from.clone()),
        size,
        name,
        side: Some(side),
        clients: Some(clients),
        file: None,
        manifest_id,
        game_folder: game_folder.map(|(f, _)| f),
        loader_part,
    };
    crate::library::commit_folder(ctx.dirs, &work, rec, ctx.report)
}

/// Deletes the logs (`*.log`, never code or a manifest) from an import's copy at `dir`, and empty folders they leave.
/// -> their bytes.
fn leave_out_logs(dir: &Path) -> Result<u64> {
    let mut size = 0;
    for f in crate::hash::dir_records(dir)? {
        if !crate::settings_files::is_log(&f.path) || !is_runtime_output(&f.path) { continue; }
        let file = dir.join(&f.path);
        std::fs::remove_file(&file).map_err(io_at(&file, "leaving out"))?;
        size += f.size;
        let mut up = file.parent();
        while let Some(folder) = up.filter(|p| *p != dir) {
            if std::fs::remove_dir(folder).is_err() { break; }
            up = folder.parent();
        }
    }
    Ok(size)
}

/// A modified EML loader beside an EML mod folder in its package (`<package>/dbghelp.dll` next to `<package>/<mod>/`, or
/// next to `<package>/mods/<mod>/`): (file name, what its own code does, `engines::EmlExtras::what`). A game folder is no
/// package: a loader there belongs to the install, not to a hand-installed mod in its mods folder.
pub fn eml_companion_loader(src: &Path) -> Option<(String, String)> {
    let parent = src.parent()?;
    let package = if parent.file_name().is_some_and(|n| n.eq_ignore_ascii_case("mods")) { parent.parent()? } else { parent };
    if [crate::game::CLIENT_EXE, crate::game::SERVER_EXE].iter().any(|exe| package.join(exe).exists()) { return None; }
    crate::engines::modified_eml_in(package)
}

/// XHL-Core's plugin description, in the folder of each XHL mod (`mods/<name>/native-plugin.ini`).
pub const XHL_PLUGIN_INI: &str = "native-plugin.ini";

/// A folder name Kiln may create under `<game>/mods/`: one plain component a Windows game folder can hold. The same rule
/// as the native core's `../mods/<folder>` check (native/core/src/profile.cpp placed_game_path) and the profile schema's
/// pattern; schema/fixtures/profile/game-folder-names.json holds the names all three are tested with. The part before
/// the first dot is the name Windows (a device) and Enshwick's loader folder are compared with.
pub fn is_game_folder_name(name: &str) -> bool {
    let stem = name.split('.').next().unwrap_or_default().to_ascii_lowercase();
    let device = matches!(stem.as_str(), "con" | "prn" | "aux" | "nul")
        || (stem.len() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem.as_bytes()[3].is_ascii_digit());
    !name.is_empty() && name.chars().count() <= 128 && !name.starts_with('.') && !name.ends_with(['.', ' '])
        && !name.chars().any(|c| c.is_control() || "/\\:*?\"<>|".contains(c)) && !device
        && stem != ENSHWICK_LOADER_FOLDER
}

/// Does a native DLL read this EML mod in the game's `mods` folder? `src` is the mod folder as dropped (an unpacked
/// archive's entry). Some((folder name, why)) when the mod's own folder holds a DLL or XHL-Core's `native-plugin.ini`
/// (the XHL mods: XHL-Core loads the plugin from `<game>/mods/<name>/`), or when its package carries a DLL mod under a
/// proxy name next to the `mods` folder that holds it (Auto Loot Plus: its dinput8.dll reads and writes
/// `mods/auto-loot-plus/config.txt` and needs the EML part there). Such a mod is placed there at activation
/// ([`place`]), and kiln-eml runs that copy, so the DLL and the Lua read the same files.
///
/// The folder is named as the package names it, without a browser's or an unpacker's copy suffix ("XHL-Auto-Loot (1)"
/// dropped on its own); a mod at an archive's root (no folder name of its own) takes its manifest's id. A folder the
/// package names under a name Kiln cannot create there (`Enshwick.Tweaks`) is not a game folder: placing it under
/// another name would not be the folder its DLL reads.
pub fn eml_game_folder(src: &Path) -> Option<(String, String)> {
    let own = src.file_name()?.to_str()?;
    let named = crate::library::strip_copy_suffix(own).to_string();
    let folder = if is_game_folder_name(&named) { named }
        else if own.starts_with(".kiln-unpack-") { manifest_id_raw(src).filter(|id| is_game_folder_name(id))? }
        else { return None };
    let files: Vec<PathBuf> = std::fs::read_dir(src).ok()?.flatten().map(|e| e.path()).filter(|p| p.is_file()).collect();
    if files.iter().any(|p| p.file_name().is_some_and(|n| n.eq_ignore_ascii_case(XHL_PLUGIN_INI))) {
        return Some((folder, "it is also an XHL-Core plugin (native-plugin.ini), which XHL-Core loads from the game's mods folder".into()));
    }
    if let Some(dll) = files.iter().find(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("dll"))) {
        let file = dll.file_name()?.to_string_lossy().into_owned();
        return Some((folder, format!("it carries {file}, which is loaded from the game's mods folder")));
    }
    let parent = src.parent()?;
    if !parent.file_name().is_some_and(|n| n.eq_ignore_ascii_case("mods")) { return None; }
    let package = parent.parent()?;
    // A game folder is no package: Steam's steam_api64.dll (or any proxy-named DLL a player put there) says nothing
    // about a hand-installed mod in its mods folder. The package's DLL is the one Library import makes its native mod.
    if [crate::game::CLIENT_EXE, crate::game::SERVER_EXE].iter().any(|exe| package.join(exe).exists()) { return None; }
    let dll = crate::library::native_bundle_proxy(package)?;
    let file = dll.file_name()?.to_string_lossy().into_owned();
    Some((folder, format!("its package's {file} reads it from the game's mods folder")))
}

/// Does `dir` hold XHL-Core's `native-plugin.ini`, spelled in any case (Windows and XHL-Core do not care)?
pub fn has_xhl_plugin_ini(dir: &Path) -> bool {
    std::fs::read_dir(dir).into_iter().flatten().flatten()
        .any(|e| e.file_name().to_str().is_some_and(|n| n.eq_ignore_ascii_case(XHL_PLUGIN_INI)) && e.path().is_file())
}

/// XHL's own plugin description beside its `native-plugin.ini` (every XHL mod since 2.x; XHL-Core reads it for the
/// plugins it loaded).
pub const XHL_PLUGIN_JSON: &str = "xhl-plugin.json";

/// The exports XHL-Core 2.1.0 looks up in a plugin DLL ("Plugin exports or ABI are invalid" without them).
pub const XHL_PLUGIN_EXPORTS: [&str; 3] = ["XhlNativePluginQuery", "XhlNativePluginStart", "XhlNativePluginRequestStop"];

/// Is `dir` an XHL-Core plugin, one XHL-Core runs, and not only a folder with a `native-plugin.ini`? That file is also
/// ShroudForge's: its DLL Manager loads the DLL `[Plugin] Dll=` names inside the package (`Dll=bin/x.dll`, Unified
/// Tweaks) with the Windows loader, no exports needed. XHL-Core 2.1.0 takes `Dll` as a file name in the plugin's folder
/// and refuses one with a path in it ("Plugin DLL or native-plugin.ini entry is missing/invalid"), and it refuses a DLL
/// without its plugin exports ([`XHL_PLUGIN_EXPORTS`]). So a folder is XHL-Core's when it has XHL's
/// [`XHL_PLUGIN_JSON`], or when nothing says otherwise: its `Dll` is a plain file name, and the DLL, when Kiln can read
/// it, exports something of XHL's (`Xhl…`; an older XHL ABI is still XHL's). Only the classification asks this: what
/// XHL-Core may load from the game's mods folder (it loads a named DLL before it looks at the exports) is
/// [`has_xhl_plugin_ini`]'s.
pub fn is_xhl_plugin(dir: &Path) -> bool {
    let Some(ini) = file_ignoring_case(dir, XHL_PLUGIN_INI) else { return false };
    if file_ignoring_case(dir, XHL_PLUGIN_JSON).is_some() { return true; }
    let Some(dll) = std::fs::metadata(&ini).ok().filter(|m| m.len() <= 64 * 1024)
        .and_then(|_| std::fs::read(&ini).ok()).and_then(|b| xhl_ini_dll(&b)) else { return true };
    if dll.contains('/') { return false; }
    let Some(path) = file_ignoring_case(dir, &dll) else { return true };
    let exports = std::fs::metadata(&path).ok().filter(|m| m.len() <= 512 << 20)
        .and_then(|_| std::fs::read(&path).ok()).and_then(|b| crate::pe::parse(&b).ok()).map(|pe| pe.exports);
    exports.is_none_or(|e| e.iter().any(|x| x.len() >= 3 && x[..3].eq_ignore_ascii_case("xhl")))
}

/// The file `name` directly in `dir`, its name in any case (Windows finds it so).
fn file_ignoring_case(dir: &Path, name: &str) -> Option<PathBuf> {
    std::fs::read_dir(dir).ok()?.flatten()
        .find(|e| e.file_name().to_str().is_some_and(|n| n.eq_ignore_ascii_case(name)) && e.path().is_file())
        .map(|e| e.path())
}

/// What the XHL-Core ini of Kiln's copy of a ShroudForge mod is renamed to while the profile has the mod off
/// ([`park_plugin_ini`]): `<its name>.kiln-off` (`native-plugin.ini.kiln-off`). XHL-Core 2.1.0 opens
/// `<mods>\<folder>\native-plugin.ini` by that name only (Windows and Wine match it in any case) and skips a folder
/// without it (one with a `mod.json` it lists as a resource-only mod); ShroudForge's DLL manager reads that name too.
/// Kiln reads the renamed file as the copy's ini ([`player_entries`]), so the copy is still the one its receipt lists.
const PARKED_INI_SUFFIX: &str = ".kiln-off";

/// The ini name a top-level file name `name` holds set aside ([`PARKED_INI_SUFFIX`], in any case), if it is one.
fn parked_ini_name(name: &str) -> Option<&str> {
    let (ini, suffix) = name.split_at_checked(name.len().checked_sub(PARKED_INI_SUFFIX.len())?)?;
    (suffix.eq_ignore_ascii_case(PARKED_INI_SUFFIX) && ini.eq_ignore_ascii_case(XHL_PLUGIN_INI)).then_some(ini)
}

/// The top-level files of `dir` that are XHL-Core's ini (any case) and the ones set aside ([`parked_ini_name`]).
fn plugin_ini_files(dir: &Path) -> Result<(Vec<String>, Vec<String>)> {
    let (mut inis, mut parked) = (Vec::new(), Vec::new());
    for e in std::fs::read_dir(dir).map_err(io_at(dir, "reading"))? {
        let e = e?;
        let Some(name) = e.file_name().to_str().map(str::to_owned) else { continue };
        if !std::fs::symlink_metadata(e.path()).is_ok_and(|m| m.is_file()) { continue; }
        if name.eq_ignore_ascii_case(XHL_PLUGIN_INI) { inis.push(name); } else if parked_ini_name(&name).is_some() { parked.push(name); }
    }
    Ok((inis, parked))
}

/// Sets the XHL-Core ini of Kiln's ShroudForge copy `dst` (under `game`) aside while the profile has the mod off: it is
/// renamed `<name>.kiln-off` in the same folder, its bytes as they are (the values the plugin or the player wrote into
/// it too). Some((ini, new name)) when it was renamed now; None when there is nothing to set aside (no ini, or it is
/// set aside already). Refused, with nothing changed, when the folder has two of them or a set-aside one is in the way.
fn park_plugin_ini(game: &Path, dst: &Path) -> Result<Option<(String, String)>> {
    refuse_symlink_path(game, dst)?;
    let (inis, parked) = plugin_ini_files(dst)?;
    let ini = match (inis.as_slice(), parked.as_slice()) {
        ([], _) => return Ok(None),
        ([ini], []) => ini.clone(),
        ([_], [p, ..]) => return Err(Error::new(ErrorCode::Refused, format!("{p} is there already, beside its native-plugin.ini"))),
        _ => return Err(Error::new(ErrorCode::Refused, format!("it has more than one native-plugin.ini ({})", inis.join(", ")))),
    };
    let to = format!("{ini}{PARKED_INI_SUFFIX}");
    let (from_path, to_path) = (dst.join(&ini), dst.join(&to));
    refuse_symlink_path(game, &from_path)?;
    refuse_symlink_path(game, &to_path)?;
    crate::durable::rename_dir(&from_path, &to_path)?;
    Ok(Some((ini, to)))
}

/// Puts the XHL-Core ini [`park_plugin_ini`] set aside in `dst` back under its own name. Some((set-aside name, ini)) when
/// it was renamed now; None when nothing is set aside. Refused, with nothing changed, when an ini of that name is there
/// again (the player put one back) or more than one is set aside.
fn unpark_plugin_ini(game: &Path, dst: &Path) -> Result<Option<(String, String)>> {
    refuse_symlink_path(game, dst)?;
    let (inis, parked) = plugin_ini_files(dst)?;
    let from = match (inis.as_slice(), parked.as_slice()) {
        (_, []) => return Ok(None),
        ([], [p]) => p.clone(),
        ([ini, ..], [p, ..]) => return Err(Error::new(ErrorCode::Refused, format!("it has a {ini} again beside {p}"))),
        _ => return Err(Error::new(ErrorCode::Refused, format!("it has more than one of them ({})", parked.join(", ")))),
    };
    let ini = parked_ini_name(&from).expect("a set-aside ini").to_string();
    let (from_path, to_path) = (dst.join(&from), dst.join(&ini));
    refuse_symlink_path(game, &from_path)?;
    refuse_symlink_path(game, &to_path)?;
    crate::durable::rename_dir(&from_path, &to_path)?;
    Ok(Some((from, ini)))
}

// ---- placing mods in their engine's folder: ShroudForge and SET always, the others for their own loader ----

/// The folder a kind's mod `id` is placed in for its engine (None: the plugin reads the library folder itself).
pub fn placed_folder(kind: ModKind, game_dir: &Path, id: &str) -> Option<PathBuf> {
    placed_folder_routed(kind, game_dir, id, &crate::sfi_routing::route_of(game_dir))
}

/// [`placed_folder`] on the route of the game's ShroudForge-format mods, decided once by the caller
/// ([`crate::sfi_routing`]): a ShroudForge mod's copy is in `<game>/mods` under Kiln's interpreter.
pub fn placed_folder_routed(kind: ModKind, game_dir: &Path, id: &str, route: &Route) -> Option<PathBuf> {
    Some(match kind {
        ModKind::ShroudForge => route.sf_mods(game_dir).join(id),
        ModKind::Set => game_dir.join(SET_MODS).join(id),
        _ => return None,
    })
}

/// The marker of a placed copy.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Marker {
    pub format: u32,
    pub kind: ModKind,
    pub id: String,
    pub version: String,
    pub hash: String,
}

/// The marker in `folder` (None: not a copy Kiln placed).
pub fn marker(folder: &Path) -> Option<Marker> {
    crate::util::read_json::<Marker>(&folder.join(MARKER)).ok().flatten()
}

/// What [`place`] did, by kind and id.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlaceReport {
    /// Copied (new or a new version).
    pub placed: Vec<String>,
    /// Already current.
    pub kept: Vec<String>,
    /// Kiln's copies removed (SET: switched off or no longer in the profile).
    pub removed: Vec<String>,
    /// ShroudForge mods whose `extended.mod.json` switch changed, and EML copies in ShroudForge's mods folder whose
    /// ShroudForge switch Kiln turned on (an older Kiln's copy without it, or one switched off in the game).
    pub switched: Vec<String>,
    /// A folder with the mod's name that the player put there: left as it is. For the own-loader kinds also a
    /// player's folder holding the same mod (the same manifest id): the own loader runs that one.
    pub own: Vec<String>,
    /// Kiln's copy whose library files changed since it was placed (the player edited the mod), or that activation
    /// cannot inspect or carry: left as it is, neither refreshed nor removed. Files the mod added and its settings files
    /// do not count. Each one is in [`PlaceReport::retained`] too, with its path and reason.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub changed: Vec<String>,
    /// The copies of [`PlaceReport::changed`]: where they are and why they stay. The mod's own loader may still run
    /// them, whatever the profile says (`mayRun`), as for [`unplace`].
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub retained: Vec<RetainedPlacement>,
    /// Per-mod notes that are not about kept files: a setting value a new ShroudForge version refuses, earlier
    /// settings that could not be read. One sentence each, `<kind>:<id>: ...`.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub warnings: Vec<String>,
    /// One sentence per entry of [`PlaceReport::own`]: the player's own folder that serves it. An activation passes
    /// them on with its notes; a reconcile of an unchanged profile does not repeat them.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub own_notes: Vec<String>,
    /// The notes of [`PlaceReport::own_notes`] about a player's own folder that may still run although the profile has
    /// its mod off (Kiln never switches it): the launcher raises these even with its notes about mod folders off, and a
    /// reconcile of an unchanged profile passes them on too (profile::refresh_active).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub safety_notes: Vec<String>,
    /// Files a mod wrote into its placed folder (its settings): one sentence per mod when they were moved to
    /// [`KEPT_MOD_FILES`] (the mod was removed, or its new version ships a file of the same name) or put back from
    /// there. Files carried into a new version of the copy are not listed: they stay where they were.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub kept_files: Vec<String>,
    /// What each installed own loader means for the profile (own_loaders::notes, after placing).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub own_loaders: Vec<crate::own_loaders::OwnLoaderNote>,
}

/// Refuse symlinks (including dangling links and Windows junctions) from `root` down to `path`.
///
/// `root` is the folder Kiln manages: the data dir, the game or server folder, a Library entry or a staging folder.
/// Every existing component below `root` must be a real folder or file. `root` itself and the folders ABOVE it belong to
/// the system and the player and may be links: Fedora Atomic and Bazzite make `/home` a link to `/var/home`, and a
/// Steam library or game folder that was moved is often a link or junction to where it is now. `root` itself is checked
/// only when it is the `path` asked about (a caller asking whether that folder is a link), or when it is a bare drive
/// (`C:`, which means that drive's current directory). A `path` that is not under `root` gets the strict check from its
/// first component on, so a caller that passes the wrong root only becomes stricter. Parent traversal (`..`) is refused
/// anywhere in `path`.
///
/// Mutation callers check the parent before creating missing components as well as the leaf.
pub fn refuse_symlink_path(root: &Path, path: &Path) -> Result<()> {
    // The prefix length (in components) from which links are refused.
    let root_len = root.components().count();
    let bare_drive = matches!(root.components().last(), Some(std::path::Component::Prefix(_)));
    let first_checked = if crate::winpath::relative_folder(root, path).is_none() {
        0
    } else if path.components().count() > root_len && !bare_drive {
        root_len + 1
    } else {
        root_len
    };
    let mut prefix = PathBuf::new();
    let mut components = path.components().enumerate().peekable();
    while let Some((index, component)) = components.next() {
        if matches!(component, std::path::Component::ParentDir) {
            return Err(Error::new(ErrorCode::Refused, format!("{}: parent traversal is not allowed", path.display())));
        }
        prefix.push(component.as_os_str());
        // An absolute Windows prefix (e.g. `\\?\C:`) needs its following root separator.
        // Drive-relative prefixes (`C:child`) still need inspection of the drive's current directory.
        if matches!(component, std::path::Component::Prefix(_))
            && matches!(components.peek(), Some((_, std::path::Component::RootDir))) { continue; }
        // `index + 1` components are in `prefix`: the folders above the managed root are not ours to judge.
        if index + 1 < first_checked { continue; }
        match std::fs::symlink_metadata(&prefix) {
            Ok(meta) => {
                #[cfg(windows)]
                let reparse = {
                    use std::os::windows::fs::MetadataExt;
                    meta.file_attributes() & 0x400 != 0
                };
                #[cfg(not(windows))]
                let reparse = false;
                if meta.file_type().is_symlink() || reparse {
                    return Err(Error::new(ErrorCode::Refused, format!("{}: symlinks are not allowed", prefix.display())));
                }
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(io_at(&prefix, "inspecting")(e)),
        }
    }
    Ok(())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct Placement {
    path: PathBuf,
    marker: Marker,
    // Includes hidden files and unexpected additions. SF's mutable switch and settings are normalized below.
    files: std::collections::BTreeMap<String, String>,
    /// Exact SF extension written by Kiln, including its last profile switch. Unlike `files`, this does not
    /// normalize settings: uninstall must not erase player edits. Old receipts have no proof and are retained.
    /// An EML copy that ships the file has it too, switched or not (ShroudForge may run the copy later, and the values
    /// the player then changes are the player's); for an older EML receipt without it see [`sf_values_changed`].
    #[serde(default, skip_serializing_if = "Option::is_none")]
    extension: Option<String>,
    /// An EML mod or non-executing native settings companion placed in `<game>/mods/` for a DLL that reads it there.
    /// The DLL may write settings into the copy, which Kiln keeps across updates ([`settings_changed`]).
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    game_folder: bool,
}

/// `managed` is the folder links are refused from (see [`refuse_symlink_path`]); the lock lives in `root` below it.
fn engine_lock(managed: &Path, root: &Path) -> Result<std::fs::File> {
    let path = root.join("engine-mods.lock");
    refuse_symlink_path(managed, &path)?;
    std::fs::create_dir_all(root).map_err(io_at(root, "creating"))?;
    let lock = std::fs::OpenOptions::new().create(true).truncate(false).read(true).write(true).open(&path)?;
    lock.lock()?;
    Ok(lock)
}

// The parent of an EML copy and the folder ShroudForge reads. The platform is explicit so host tests
// exercise the Windows decision used by placement, without a Windows filesystem.
fn sf_reads_parent(parent: &Path, root: &Path, windows: bool) -> bool {
    if windows {
        #[cfg(windows)]
        { same_folder(parent, root) }
        #[cfg(not(windows))]
        { crate::winpath::windows_same_folder(&parent.to_string_lossy(), &root.to_string_lossy()) }
    } else {
        crate::winpath::same_folder(parent, root)
    }
}

// Receipts, journals and the current game may use different spellings of the same Windows folder. Equality is
// never permission to follow links: mutation paths still pass refuse_symlink_path and all receipt/content checks.
fn in_folder(path: &Path, folder: &Path) -> bool {
    path.parent().is_some_and(|parent| same_folder(parent, folder))
}

fn same_parent(a: &Path, b: &Path) -> bool {
    a.parent().zip(b.parent()).is_some_and(|(a, b)| same_folder(a, b))
}

fn placements_file(game: &Path) -> PathBuf {
    game.join("kiln/state/library-placements.json")
}

fn placements(game: &Path) -> Result<Vec<Placement>> {
    let file = placements_file(game);
    refuse_symlink_path(game, &file)?;
    let mut entries: Vec<Placement> = crate::util::read_json(&file)?.unwrap_or_default();
    // A copy placed in ShroudForge's mods folder while a launcher on Windows read its `paths.mods` with Windows'
    // verbatim prefix (`\\?\C:\…\mods`, before 0.2.0-dev.29): the same folder, now named without it
    // (sf_paths::windows_folder), so its receipt still names the copy. Of two receipts that then name one folder the
    // later one is current (put_placement appends).
    for r in &mut entries {
        if let Some(s) = r.path.to_str().filter(|s| s.starts_with(r"\\?\")) {
            let plain = crate::winpath::plain_path(s);
            if plain.len() != s.len() { r.path = PathBuf::from(plain.into_owned()); }
        }
    }
    let mut kept: Vec<Placement> = Vec::new();
    for receipt in entries.into_iter().rev() {
        if !kept.iter().any(|r| same_folder(&r.path, &receipt.path)) { kept.push(receipt); }
    }
    kept.reverse();
    Ok(kept)
}

// Keep the spelling dev.28 keys its own-loader receipts by. DLL companion receipts are
// keyed by the game folder instead, so they must not acquire ShroudForge's spelling.
#[cfg(any(windows, test))]
fn compatible_receipt_path(path: &str, kind: ModKind, game_folder: bool, sf_root: &str) -> String {
    if !game_folder && matches!(kind, ModKind::ShroudForge | ModKind::Eml) {
        #[cfg(windows)]
        if !in_folder(Path::new(path), Path::new(sf_root)) { return path.to_owned(); }
        if let Some(rest) = crate::winpath::windows_below(sf_root, path).filter(|rest| rest.len() == 1) {
            return format!("{}\\{}", sf_root.trim_end_matches(['\\', '/']), rest[0]);
        }
    }
    path.to_owned()
}

thread_local! {
    /// Whether the route of the operation running on this thread is the interpreter's ([`RouteScope`]).
    static OPERATION_ROUTE: std::cell::Cell<Option<bool>> = const { std::cell::Cell::new(None) };
}

/// The route of one operation ([`place_routed`], [`unplace`], [`adopt`], [`recover_placements`]) for every receipt
/// it saves: [`legacy_receipt_root`] spells them by it and never decides the route again while the operation runs (the
/// activation passes the route it froze, which kiln.json may no longer say). The earlier one comes back when it ends.
struct RouteScope(Option<bool>);

impl RouteScope {
    fn enter(route: &Route) -> Self {
        RouteScope(OPERATION_ROUTE.with(|r| r.replace(Some(route.interpreter()))))
    }
}

impl Drop for RouteScope {
    fn drop(&mut self) {
        OPERATION_ROUTE.with(|r| r.set(self.0));
    }
}

/// Is the route of the operation on this thread the interpreter's ([`RouteScope`]; outside one, the route kiln.json
/// gives now)?
#[cfg(any(windows, all(test, feature = "sfi-scan")))]
fn operation_interpreter(game: &Path) -> bool {
    OPERATION_ROUTE.with(|r| r.get()).unwrap_or_else(|| crate::sfi_routing::route_of(game).interpreter())
}

/// The folder whose spelling dev.28's receipts keep ([`compatible_receipt_path`]): ShroudForge's mods folder as the
/// older launcher named it. None under Kiln's interpreter: ShroudForge's config is not read then, and its copies are in
/// `<game>/mods` (the spelling only; [`placements`] reads both alike).
#[cfg(windows)]
fn legacy_receipt_root(game: &Path) -> Option<PathBuf> {
    // (the operation's route, not one decided again here)
    if operation_interpreter(game) {
        return None;
    }
    Some(crate::sf_paths::legacy_mods_directory(game))
}

fn save_placements(game: &Path, entries: &[Placement]) -> Result<()> {
    #[cfg(test)]
    if tests::FAIL_SAVE_PLACEMENTS.with(|f| f.replace(false)) { return Err(Error::invalid("injected receipt write failure")); }
    // (tests: the route a save spells its receipts by)
    #[cfg(all(test, feature = "sfi-scan"))]
    route_scope_tests::SAVED_ON.with(|s| s.borrow_mut().push(operation_interpreter(game)));
    let file = placements_file(game);
    refuse_symlink_path(game, &file)?;
    let parent = file.parent().expect("receipt parent");
    crate::durable::ensure_dir(parent)?;
    #[cfg(windows)]
    let compatible: Vec<Placement> = match legacy_receipt_root(game) {
        Some(root) => entries.iter().cloned().map(|mut r| {
            r.path = PathBuf::from(compatible_receipt_path(&r.path.to_string_lossy(), r.marker.kind,
                r.game_folder, &root.to_string_lossy()));
            r
        }).collect(),
        None => entries.to_vec(),
    };
    #[cfg(windows)]
    let entries = compatible.as_slice();
    crate::durable::json(&file, &entries, &entries.iter().map(|r| r.path.clone()).collect::<Vec<_>>())
}

/// `<game>/kiln/state/placement-journal.json`: the last publication Kiln began at each placed path ([`Publication`]).
fn journal_file(game: &Path) -> PathBuf {
    game.join("kiln/state/placement-journal.json")
}

/// One publication of a copy ([`copy_in_with`]), written durably before the old copy is parked: where, the marker of
/// the copy it replaces, the receipt it publishes, and where the old copy is parked until that receipt is written.
/// It stays after the publication (the record of the last one at that path), until the path's receipt moves on.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Publication {
    path: PathBuf,
    #[serde(default)]
    from: Option<Marker>,
    to: Placement,
    #[serde(default)]
    parked: Option<PathBuf>,
}

fn publications(game: &Path) -> Result<Vec<Publication>> {
    let file = journal_file(game);
    refuse_symlink_path(game, &file)?;
    crate::util::read_json::<Vec<Publication>>(&file)
        .map(|v| v.unwrap_or_default())
        .map_err(|e| Error::new(e.code, format!("{}: publication recovery left the game unchanged: {}", file.display(), e.message)))
}

fn save_publications(game: &Path, all: &[Publication]) -> Result<()> {
    let file = journal_file(game);
    refuse_symlink_path(game, &file)?;
    let parent = file.parent().expect("journal parent");
    crate::durable::ensure_dir(parent)?;
    let mut text = serde_json::to_string_pretty(all)?;
    text.push('\n');
    crate::durable::journal(&file, text.as_bytes(), &[], 0, 0)
}

/// Records the publication `p` (replacing the last one at its path) before anything of it happens.
fn begin_publication(game: &Path, p: Publication) -> Result<()> {
    let mut all = publications(game)?;
    all.retain(|x| !same_folder(&x.path, &p.path));
    all.push(p);
    save_publications(game, &all)
}

fn staging_name(dir: &Path) -> bool {
    dir.file_name().and_then(|n| n.to_str()).and_then(|n| n.strip_prefix(".kiln-place-"))
        .is_some_and(|tag| tag.len() == 12 && tag.bytes().all(|b| b.is_ascii_hexdigit()))
}

/// A game-side journal is untrusted input: it can name only a real placement and its sibling staging tree.
fn validate_publication(game: &Path, p: &Publication, route: &Route) -> Result<()> {
    if !same_folder(&p.path, &p.to.path) { return Err(Error::invalid("publication and receipt paths differ")); }
    if p.to.marker.format != 1 || !crate::manifest::is_mod_id(&p.to.marker.id)
        || p.from.as_ref().is_some_and(|f| f.format != 1 || f.kind != p.to.marker.kind || f.id != p.to.marker.id) {
        return Err(Error::invalid("publication markers do not identify the same mod"));
    }
    // (a publication of the other route's folder, after a route change: settled, then swept)
    check_placement_path(game, &p.to, route).or_else(|e| if other_route_folder(game, &p.to, route) { Ok(()) } else { Err(e) })?;
    if !p.path.file_name().and_then(|n| n.to_str()).is_some_and(is_game_folder_name) {
        return Err(Error::invalid("unsafe publication folder name"));
    }
    refuse_symlink_path(game, &p.path)?;
    if let Some(parked) = &p.parked {
        let dir = parked.parent().ok_or_else(|| Error::invalid("parked copy without parent"))?;
        if parked.file_name().is_none_or(|n| n != "old") || !same_parent(dir, &p.path) || !staging_name(dir) {
            return Err(Error::invalid("unsafe parked publication path"));
        }
        refuse_symlink_path(game, parked)?;
    }
    Ok(())
}

/// Clean up the old copy after the replacement receipt was saved. Record the cleanup before deleting any files,
/// so the staging sweep can finish it even after the publication journal moves on.
fn drop_parked(game: &Path, p: &Publication, route: &Route) -> Result<bool> {
    let Some(parked) = &p.parked else { return Ok(false) };
    validate_publication(game, p, route)?;
    match std::fs::symlink_metadata(parked) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(true),
        Err(e) => return Err(io_at(parked, "inspecting")(e)),
        Ok(meta) if !meta.is_dir() => return Ok(false),
        Ok(_) => {}
    }
    // A saved receipt alone does not prove the replacement survived. Never discard the only old tree.
    if !p.path.is_dir() || !holds_receipt(&p.path, &p.to) || marker(&p.path).as_ref() != Some(&p.to.marker) {
        return Ok(false);
    }
    let folder = parked.parent().expect("validated parent");
    let Some(from) = &p.from else {
        // The folder replaced had no marker: a Flame mod's folder holding only what the mod wrote, adopted with those
        // files (they are in the new copy now). Nothing identifies it for a later sweep, so it goes whole, and only
        // while the journal still names it.
        if marker(parked).is_some() || !plain_staging_tree(parked) { return Ok(false); }
        std::fs::remove_dir_all(parked).map_err(io_at(parked, "removing"))?;
        if std::fs::remove_dir(folder).is_ok() && let Some(parent) = folder.parent() { let _ = crate::durable::flush_dir(parent); }
        return Ok(true);
    };
    let s = Staging {
        folder: folder.to_path_buf(),
        path: p.path.clone(),
        marker: p.to.marker.clone(),
        game_folder: p.to.game_folder,
        parked: Some(from.clone()),
    };
    let mut all = stagings(game)?;
    if !all.contains(&s) {
        refuse_symlink_path(game, &parked.join(MARKER))?;
        if marker(parked).as_ref() != Some(from) { return Ok(false); }
        all.retain(|entry| entry.folder != s.folder);
        all.push(s.clone());
        save_stagings(game, &all)?;
    }
    settle_staging(&s)
}

/// What a stop inside a publication left ([`copy_in_with`]), before anything looks at the copies ([`place`],
/// [`unplace`]). By the journal and the receipt at each path: a publication whose receipt is written only loses its
/// parked old copy; one stopped after the new copy was published (its marker and every Library file exactly what the
/// journal says it published, and it replaced a copy whose receipt is still the current one) gets that receipt now;
/// one stopped after the old copy was parked and before the new one was published gets the old copy back where it was.
/// A folder without a receipt is never adopted (a first placement stopped before its receipt stays the player's, as
/// before). A receipt that moved on, or a copy that is neither, ends the
/// record and nothing is touched: a mismatch is never resolved by trusting a receipt (`owned` still refuses it).
fn recover_journal(game: &Path, receipts: &mut Vec<Placement>, route: &Route) -> Result<(Vec<String>, Vec<Publication>)> {
    let all = publications(game)?;
    // A moved install can retain completed records keyed by its old absolute root. Never inspect or mutate
    // those paths; retain the record and report it, as with its old delivery receipts.
    let moved = |p: &Publication| crate::winpath::relative_folder(game, &p.path).is_none() && check_placement_path(game, &p.to, route).is_err()
        && receipts.iter().any(|r| same_folder(&r.path, &p.path) && r.marker == p.to.marker && r.files == p.to.files);
    let mut untouched = Vec::new();
    let mut notes = Vec::new();
    for p in &all {
        if moved(p) {
            untouched.push(p.path.clone());
            notes.push(format!("{}: completed placement journal belongs to another game path (the game moved?); left untouched", p.path.display()));
        } else if let Err(e) = validate_publication(game, p, route) {
            if e.code != ErrorCode::Refused { return Err(e); }
            // A linked/changed placement remains player-owned. Leave its journal entry and let normal
            // placement/cleanup produce the existing retained-folder report instead of aborting unrelated mods.
            untouched.push(p.path.clone());
            notes.push(format!("{}: publication recovery left this folder untouched: {}", p.path.display(), e.message));
        }
    }
    let (mut keep, mut changed, mut receipts_changed) = (Vec::new(), false, false);
    for mut p in all {
        if untouched.iter().any(|path| same_folder(path, &p.path)) { keep.push(p); continue; }
        if refuse_symlink_path(game, &p.path).is_err() { changed = true; continue; }
        let current = receipts.iter().find(|r| same_folder(&r.path, &p.path));
        if current.is_some_and(|r| r.marker == p.to.marker && r.files == p.to.files) {
            if !p.path.is_dir() && p.parked.as_ref().is_some_and(|old| old.is_dir()) {
                return Err(Error::new(ErrorCode::Refused, format!("{}: published copy is missing; preserved its parked old copy for recovery", p.path.display())));
            }
            keep.push(p);
            continue;
        }
        changed = true;
        if current.map(|r| r.marker.clone()) != p.from { continue; } // the receipt moved on: nothing of this to finish
        // only a publication that replaced a copy Kiln held (its receipt still the current one): a folder without a
        // receipt (a first placement stopped before its receipt, or one whose receipt is gone) is never adopted
        // (the same reading of the copy as placement's: a game-folder copy carries the player's settings by its rules)
        let published = p.from.is_some() && p.path.is_dir() && marker(&p.path).as_ref() == Some(&p.to.marker)
            && holds_receipt(&p.path, &p.to);
        if published {
            receipts.retain(|r| !same_folder(&r.path, &p.path));
            receipts.push(p.to.clone());
            receipts_changed = true;
            keep.push(p);
            continue;
        }
        if std::fs::symlink_metadata(&p.path).is_err() && p.from.is_some()
            && let Some(parked) = p.parked.clone()
            && refuse_symlink_path(game, &parked).is_ok() && parked.is_dir() && marker(&parked) == p.from
        {
            crate::durable::rename_dir(&parked, &p.path)?;
            // The old copy is home. Remove only the verified unused staged replacement, then an empty container.
            let dir = parked.parent().expect("validated parent");
            let new = dir.join("new");
            if marker(&new).as_ref() == Some(&p.to.marker) && holds_receipt(&new, &p.to) {
                refuse_symlink_path(game, &new)?;
                let _ = std::fs::remove_dir_all(&new);
            }
            let _ = std::fs::remove_dir(dir);
        }
    }
    if receipts_changed { save_placements(game, receipts)?; }
    for p in &mut keep {
        if untouched.contains(&p.path) { continue; }
        match drop_parked(game, p, route) {
            Ok(true) => { p.parked = None; changed = true; }
            Ok(false) => {}
            Err(e) => {
                let folder = p.parked.as_deref().and_then(Path::parent).expect("parked cleanup requires an old copy");
                notes.push(staging_cleanup_note(folder, &e));
            }
        }
    }
    if changed { save_publications(game, &keep)?; }
    Ok((notes, keep))
}

/// [`recover_journal`], then [`sweep_staging`]: what a stop inside a placement left, before anything looks at the copies.
fn recover_publications(game: &Path, receipts: &mut Vec<Placement>, route: &Route) -> Result<Vec<String>> {
    let (mut notes, journal) = recover_journal(game, receipts, route)?;
    notes.extend(sweep_staging(game, route, &journal));
    Ok(notes)
}

// ---- the staging folders of a placement ----
//
// A placement stages its copy in a hidden folder beside it (`.kiln-place-<12 hex>`, [`copy_in_with`]). The publication
// journal cannot name that folder for every stop: a first copy has no parked copy, and the journal is written only
// after the copy is staged. So the folder is named in a record of its own, durably, before it is made, and the next
// placement or uninstall takes out what a stop left of it. A file of its own: the journal's entries stay exactly as
// older Kilns read them (they refuse a field they do not know), and older Kilns never read this one.

/// `<game>/kiln/state/placement-staging.json`: the staging folders of the placements begun and not cleaned up yet.
fn staging_file(game: &Path) -> PathBuf {
    game.join("kiln/state/placement-staging.json")
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct StagingRecord {
    format: u32,
    #[serde(default)]
    folders: Vec<Staging>,
}

/// One staging folder and the identity of its replacement and any old copy cleared for deletion.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Staging {
    folder: PathBuf,
    path: PathBuf,
    marker: Marker,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    game_folder: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    parked: Option<Marker>,
}

/// The largest staging record Kiln reads: far more entries than the folders a game ever keeps.
const MAX_STAGING_RECORD: u64 = 1024 * 1024;

/// The recorded staging folders. A record that cannot be read, of another format, or not a file of at most
/// [`MAX_STAGING_RECORD`] bytes names none: their folders stay. Never more than that is read (nor a pipe opened), so
/// the record cannot hold up a placement.
fn stagings(game: &Path) -> Result<Vec<Staging>> {
    use std::io::Read;
    let file = staging_file(game);
    refuse_symlink_path(game, &file)?;
    if !std::fs::symlink_metadata(&file).is_ok_and(|m| m.is_file() && m.len() <= MAX_STAGING_RECORD) { return Ok(Vec::new()); }
    let mut text = Vec::new();
    if std::fs::File::open(&file).and_then(|f| f.take(MAX_STAGING_RECORD + 1).read_to_end(&mut text)).is_err()
        || text.len() as u64 > MAX_STAGING_RECORD {
        return Ok(Vec::new());
    }
    let text = text.strip_prefix(b"\xef\xbb\xbf").unwrap_or(&text);
    Ok(serde_json::from_slice::<StagingRecord>(text).ok().filter(|r| r.format == 1).map(|r| r.folders).unwrap_or_default())
}

/// Writes the record durably; with no folder left it goes.
fn save_stagings(game: &Path, all: &[Staging]) -> Result<()> {
    let file = staging_file(game);
    refuse_symlink_path(game, &file)?;
    if all.is_empty() {
        return match std::fs::remove_file(&file) {
            Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(io_at(&file, "removing")(e)),
            _ => Ok(()),
        };
    }
    crate::durable::json(&file, &StagingRecord { format: 1, folders: all.to_vec() }, &[])
}

/// The entry of one staging folder in the record, from before the folder is made until it is gone. A stop leaves the
/// entry (a crash runs no drop; a panic is one too); otherwise its drop ends the entry once the folder's removal is on
/// disk (its parent folder flushed), and keeps it while the folder stays (a failed publication preserves it for
/// recovery, or Windows did not let it be removed).
struct StagingGuard {
    game: PathBuf,
    folder: PathBuf,
}

impl StagingGuard {
    /// Names a new staging folder beside `dst` (the copy of `m` it stages) in the record, durably, before it is made.
    fn begin(game: &Path, dst: &Path, m: &Marker, game_folder: bool) -> Result<StagingGuard> {
        let parent = dst.parent().ok_or_else(|| Error::invalid("no mod parent"))?;
        let folder = parent.join(format!(".kiln-place-{}", crate::hash::hex(&crate::util::random_bytes::<6>()?)));
        let mut all = stagings(game)?;
        all.retain(|s| s.folder != folder);
        all.push(Staging { folder: folder.clone(), path: dst.to_path_buf(), marker: m.clone(), game_folder, parked: None });
        save_stagings(game, &all)?;
        Ok(StagingGuard { game: game.to_path_buf(), folder })
    }

    /// Makes the folder (never one that is there already: then the entry goes, and the folder is not Kiln's).
    fn create(&self) -> Result<crate::library::TempDir> {
        crate::library::TempDir::create_new(self.folder.clone()).inspect_err(|_| { let _ = end_staging(&self.game, &self.folder); })
    }
}

impl Drop for StagingGuard {
    fn drop(&mut self) {
        if std::thread::panicking() || std::fs::symlink_metadata(&self.folder).is_ok() { return; }
        // the folder's removal on disk first: an entry never goes before its folder (a failed flush keeps it, and the
        // next sweep finds the folder gone)
        if self.folder.parent().is_some_and(|parent| crate::durable::flush_dir(parent).is_err()) { return; }
        let _ = end_staging(&self.game, &self.folder);
    }
}

fn end_staging(game: &Path, folder: &Path) -> Result<()> {
    let mut all = stagings(game)?;
    let n = all.len();
    all.retain(|s| s.folder != folder);
    if all.len() != n { save_stagings(game, &all)?; }
    Ok(())
}

/// Is `s` a staging folder of the shape Kiln makes: `.kiln-place-<12 hex>`, directly beside the copy it stages, in that
/// copy's engine mod folder (the one the copy's receipt would name), with no link on the way?
fn staging_shape(game: &Path, s: &Staging, route: &Route) -> bool {
    if !staging_name(&s.folder)
        || s.folder.parent().is_none() || s.folder.parent() != s.path.parent()
        || !s.path.file_name().and_then(|n| n.to_str()).is_some_and(is_game_folder_name)
        || s.marker.format != 1 || !crate::manifest::is_mod_id(&s.marker.id)
        || s.parked.as_ref().is_some_and(|old| old.format != 1 || old.kind != s.marker.kind || old.id != s.marker.id) {
        return false;
    }
    let r = Placement { path: s.path.clone(), marker: s.marker.clone(), files: Default::default(), extension: None, game_folder: s.game_folder };
    (check_placement_path(game, &r, route).is_ok() || other_route_folder(game, &r, route)) && refuse_symlink_path(game, &s.folder).is_ok()
}

/// A staging tree may contain only regular files and directories.
fn plain_staging_tree(root: &Path) -> bool {
    let real_dir = |p: &Path| std::fs::symlink_metadata(p).is_ok_and(|meta| meta.is_dir() && !crate::quick::import_is_link(&meta));
    if !real_dir(root) { return false; }
    let mut stack = vec![root.to_path_buf()];
    while let Some(dir) = stack.pop() {
        let Ok(entries) = std::fs::read_dir(&dir) else { return false };
        for e in entries {
            let Ok(meta) = e.and_then(|e| { let p = e.path(); std::fs::symlink_metadata(&p).map(|m| (p, m)) }) else { return false };
            let (path, meta) = meta;
            if crate::quick::import_is_link(&meta) { return false; }
            if meta.is_dir() { stack.push(path); } else if !meta.is_file() { return false; }
        }
    }
    true
}

/// A new copy may have been interrupted before its marker was written.
fn staged_copy(new: &Path, m: &Marker) -> bool {
    if !plain_staging_tree(new) { return false; }
    match std::fs::symlink_metadata(new.join(MARKER)) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => true,
        Ok(_) => marker(new).as_ref() == Some(m),
        Err(_) => false,
    }
}

/// Remove a verified old copy's contents before its marker, so a failure can be retried using the same identity.
fn remove_parked_copy(old: &Path, expected: &Marker) -> Result<bool> {
    if !plain_staging_tree(old) { return Ok(false); }
    let marker_path = old.join(MARKER);
    match std::fs::symlink_metadata(&marker_path) {
        Ok(meta) if meta.is_file() && marker(old).as_ref() == Some(expected) => {}
        // The cleanup may have stopped after deleting the marker. Only an empty directory can go at this point.
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            return match std::fs::remove_dir(old) {
                Ok(()) => Ok(true),
                Err(e) if e.kind() == std::io::ErrorKind::DirectoryNotEmpty => Ok(false),
                Err(e) => Err(e.into()),
            };
        }
        Ok(_) => return Ok(false),
        Err(e) => return Err(e.into()),
    }
    for entry in std::fs::read_dir(old)? {
        let entry = entry?;
        if entry.file_name() == MARKER { continue; }
        let path = entry.path();
        if entry.file_type()?.is_dir() {
            std::fs::remove_dir_all(path)?;
        } else {
            #[cfg(windows)]
            crate::util::make_writable(&path)?;
            std::fs::remove_file(path)?;
        }
    }
    // The marker goes only once it is all that is left: a listing read while its entries go need not show each one,
    // and a file deleted while another program has it open can stay listed until that program lets go of it.
    if std::fs::read_dir(old)?.any(|e| !e.is_ok_and(|e| e.file_name() == MARKER)) {
        return Err(Error::new(ErrorCode::Io, format!("{} still holds files", old.display())));
    }
    crate::durable::flush_dir(old)?;
    crate::kept::crash_point(crate::kept::Step::ParkedContentsRemoved);
    #[cfg(windows)]
    crate::util::make_writable(&marker_path)?;
    std::fs::remove_file(marker_path)?;
    std::fs::remove_dir(old)?;
    Ok(true)
}

/// Remove the one copy the record names, then its empty staging folder.
fn settle_staging(s: &Staging) -> Result<bool> {
    let meta = match std::fs::symlink_metadata(&s.folder) {
        // (gone: its removal on disk before the entry goes, as at the end of a placement)
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            if let Some(parent) = s.folder.parent() { let _ = crate::durable::flush_dir(parent); }
            return Ok(true);
        }
        Err(e) => return Err(e.into()),
        Ok(meta) => meta,
    };
    if !meta.is_dir() || crate::quick::import_is_link(&meta) { return Ok(false); }
    let expected = if s.parked.is_some() { "old" } else { "new" };
    let mut copy = None;
    for e in std::fs::read_dir(&s.folder)? {
        let e = e?;
        if e.file_name() != expected { return Ok(false); }
        copy = Some(e.path());
    }
    if let Some(copy) = copy {
        if let Some(old) = &s.parked {
            if !remove_parked_copy(&copy, old)? { return Ok(false); }
        } else {
            if !staged_copy(&copy, &s.marker) { return Ok(false); }
            std::fs::remove_dir_all(&copy)?;
        }
    }
    std::fs::remove_dir(&s.folder)?;
    if let Some(parent) = s.folder.parent() { let _ = crate::durable::flush_dir(parent); }
    Ok(true)
}

fn staging_cleanup_note(folder: &Path, error: &Error) -> String {
    format!("{}: the temporary folder of a placement could not be removed yet ({}); Kiln tries again next time",
        folder.display(), error.message)
}

/// The staging folders a stop inside a placement left ([`staging_file`]), after the journal's recovery put back or
/// finished what it names. Only a folder the record names, of the shape Kiln makes ([`staging_shape`]), is looked at,
/// and only its staged copy or an old copy cleared for deletion goes ([`settle_staging`]). While the journal still
/// names an old copy, journal recovery verifies the replacement before each cleanup attempt.
fn sweep_staging(game: &Path, route: &Route, journal: &[Publication]) -> Vec<String> {
    if std::fs::symlink_metadata(staging_file(game)).is_err() { return Vec::new(); }
    let all = match stagings(game) {
        Ok(all) => all,
        Err(e) => return vec![format!("the record of interrupted placements could not be read: {}", e.message)],
    };
    let (n, mut keep, mut notes) = (all.len(), Vec::new(), Vec::new());
    for s in all {
        if !staging_shape(game, &s, route)
            || s.parked.is_some() && journal.iter().any(|p| p.parked.as_deref() == Some(s.folder.join("old").as_path())) {
            keep.push(s);
            continue;
        }
        match settle_staging(&s) {
            Ok(true) => {}
            Ok(false) => keep.push(s),
            Err(e) => {
                notes.push(staging_cleanup_note(&s.folder, &e));
                keep.push(s);
            }
        }
    }
    if keep.len() != n && let Err(e) = save_stagings(game, &keep) {
        notes.push(format!("the record of interrupted placements could not be updated: {}", e.message));
    }
    notes
}

// ---- a route change: Kiln's copies of ShroudForge-format mods follow the route ----
//
// The two routes of ShroudForge-format mods (crate::sfi_routing) read different folders when ShroudForge's own config
// names another one than `<game>/mods`: main's route that folder, Kiln's interpreter `<game>/mods`. A copy Kiln placed
// for one route is not run by the other, and one left in `<game>/mods` that is an XHL-Core plugin too would be loaded by
// XHL-Core alone (inbox 86). So on a route change Kiln's copies (by their receipts, never a folder that is not Kiln's)
// move to the folder of the route that runs now, with the settings and files the mod wrote; one that cannot move is
// removed when nothing of the player's is in it, else it stays switched off with its XHL-Core ini set aside, and the
// result says so. The other route's folder is never read on the interpreter's route below `<game>/shroudforge`; main's
// route sweeps `<game>/mods` only after the interpreter's route placed there ([`ROUTE_RECORD`]), so main's own
// behaviour (a config changed by hand) is as it was.

/// `<game>/kiln/state/sfi-route.json`: the interpreter's route placed Kiln's copies of ShroudForge-format mods in
/// `<game>/mods`. Written before the first copy goes there; removed once main's route has no copy of Kiln's left there.
#[cfg(feature = "sfi-scan")]
pub(crate) const ROUTE_RECORD: &str = "kiln/state/sfi-route.json";

#[cfg(feature = "sfi-scan")]
fn interpreter_route_recorded(game: &Path) -> bool {
    let f = game.join(ROUTE_RECORD);
    refuse_symlink_path(game, &f).is_ok()
        && crate::util::read_json::<serde_json::Value>(&f).ok().flatten().is_some_and(|v| v["format"] == 1 && v["route"] == "interpreter")
}

#[cfg(feature = "sfi-scan")]
fn record_interpreter_route(game: &Path, on: bool) -> Result<()> {
    let f = game.join(ROUTE_RECORD);
    refuse_symlink_path(game, &f)?;
    if on {
        if interpreter_route_recorded(game) { return Ok(()); }
        return crate::durable::json(&f, &serde_json::json!({"format": 1, "route": "interpreter"}), &[]);
    }
    match std::fs::remove_file(&f) {
        Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(io_at(&f, "removing")(e)),
        _ => Ok(()),
    }
}

/// A copy of a ShroudForge-format mod: a ShroudForge mod's, or an EML mod's in the folder ShroudForge-format mods are in.
#[cfg(feature = "sfi-scan")]
fn sf_route_copy(r: &Placement) -> bool {
    r.marker.kind == ModKind::ShroudForge || (r.marker.kind == ModKind::Eml && !r.game_folder)
}

/// Is `r` Kiln's copy in the folder of the other route (a route change left it there)? On the interpreter's route: a
/// copy of a ShroudForge-format mod anywhere in the game folder but `<game>/mods`, never below `<game>/shroudforge` or
/// `<game>/kiln` (ShroudForge's config is not read: the receipt names the folder). On main's route: a ShroudForge mod's
/// copy in `<game>/mods` while ShroudForge reads another folder, after the interpreter's route placed there
/// ([`ROUTE_RECORD`]). The folder is its mod's id, as Kiln names its copies; a link is never one.
#[cfg(feature = "sfi-scan")]
fn other_route_folder(game: &Path, r: &Placement, route: &Route) -> bool {
    if !sf_route_copy(r) || !r.path.file_name().and_then(|n| n.to_str()).is_some_and(|n| n == r.marker.id && is_game_folder_name(n)) {
        return false;
    }
    let Some(parent) = r.path.parent() else { return false };
    let mods = game.join(crate::sfi_routing::INTERPRETER_MODS);
    let first = |p: &Path| crate::winpath::relative_folder(game, p)
        .and_then(|rest| rest.split('/').next().map(str::to_ascii_lowercase));
    match route {
        // (the same folder as Windows names it is not another: `Mods` there is `mods`)
        Route::Interpreter(_) => !sf_reads_parent(parent, &mods, cfg!(windows)) && !same_folder(parent, game) && crate::winpath::relative_folder(game, parent).is_some()
            && !matches!(first(parent).as_deref(), Some("shroudforge" | "kiln")) && refuse_symlink_path(game, &r.path).is_ok(),
        Route::Legacy(Legacy::Off) => false,
        Route::Legacy(_) => r.marker.kind == ModKind::ShroudForge && same_folder(parent, &mods) && interpreter_route_recorded(game)
            && !sf_reads_parent(&mods, &route.sf_mods(game), cfg!(windows)) && refuse_symlink_path(game, &r.path).is_ok(),
    }
}

#[cfg(not(feature = "sfi-scan"))]
fn other_route_folder(_: &Path, _: &Placement, _: &Route) -> bool {
    false
}

/// A route change ([`other_route_folder`]): Kiln's copies in the other route's folder go to this route's, before
/// anything else is placed. On the interpreter's route the record that it placed in `<game>/mods` is written first
/// ([`ROUTE_RECORD`]); on main's route it goes once no copy of Kiln's is left there (or both routes read that folder).
/// One copy that cannot be swept never stops the others or the placement.
#[cfg(feature = "sfi-scan")]
fn sweep_other_route(dirs: &DataDirs, profile: &crate::profile::Profile, game: &Path, receipts: &mut Vec<Placement>,
                     rep: &mut PlaceReport, route: &Route) -> Result<()> {
    let mods = game.join(crate::sfi_routing::INTERPRETER_MODS);
    match route {
        Route::Legacy(Legacy::Off) => return Ok(()),
        Route::Interpreter(_) => {
            if !profile.mods.shroudforge.is_empty() || !profile.mods.eml.is_empty() || receipts.iter().any(sf_route_copy) {
                record_interpreter_route(game, true)?;
            }
        }
        Route::Legacy(_) => if !interpreter_route_recorded(game) { return Ok(()) },
    }
    let root = route.sf_mods(game);
    let mut swept = Vec::new();
    let mut found: Vec<Placement> = receipts.iter().filter(|r| other_route_folder(game, r, route)).cloned().collect();
    found.sort_by(|a, b| a.path.cmp(&b.path));
    for r in found {
        sweep_one(dirs, game, receipts, rep, &r, &root);
        swept.push(r.path);
    }
    // the publications recorded at a swept folder are settled (recover_publications finished them first)
    if !swept.is_empty() {
        let all = publications(game)?;
        let keep: Vec<Publication> = all.iter().filter(|p| !swept.iter().any(|path| same_folder(path, &p.path)) || receipts.iter().any(|r| same_folder(&r.path, &p.path))).cloned().collect();
        if keep.len() != all.len() { save_publications(game, &keep)?; }
    }
    if matches!(route, Route::Legacy(_)) && (sf_reads_parent(&mods, &root, cfg!(windows))
        || !receipts.iter().any(|r| r.marker.kind == ModKind::ShroudForge && in_folder(&r.path, &mods))) {
        record_interpreter_route(game, false)?;
    }
    Ok(())
}

/// One copy of Kiln's in the other route's folder ([`sweep_other_route`]): moved to `root` when nothing is at its place
/// there, else removed when nothing of the player's is in it, else left switched off with its XHL-Core ini set aside.
#[cfg(feature = "sfi-scan")]
fn sweep_one(dirs: &DataDirs, game: &Path, receipts: &mut Vec<Placement>, rep: &mut PlaceReport, r: &Placement, root: &Path) {
    let (kind, id) = (r.marker.kind, r.marker.id.as_str());
    let tag = format!("{}:{id}", kind.as_str());
    let old = r.path.clone();
    let new = root.join(id);
    if std::fs::symlink_metadata(&old).is_err() {
        if let Err(e) = remove_placement(game, receipts, &old) {
            rep.warnings.push(format!("{tag}: could not clear its old placement receipt: {}", e.message));
        }
        return;
    }
    let left = "it is in the mods folder of the ShroudForge backend used before, which does not run now";
    let have = match owned(game, receipts, &old, kind, id) {
        Ok(Some(h)) => h,
        Ok(None) => return retain_off(rep, tag, &old, format!("{left}; placement ownership could not be verified, so Kiln leaves it"), true),
        Err(e) => return retain_off(rep, tag, &old, format!("{left}; {}", reason_at(&old, e.message)), true),
    };
    let mut why = Vec::new();
    if std::fs::symlink_metadata(&new).is_err() {
        match move_copy(game, receipts, r, &new) {
            Ok(()) => {
                rep.kept_files.push(format!("{tag}: Kiln moved its copy from {} to {}, the mods folder of the ShroudForge backend \
                    that runs now; its settings and the files the mod wrote went with it", old.display(), new.display()));
                return;
            }
            Err(e) => why.push(format!("it could not be moved to {} ({})", new.display(), e.message)),
        }
    } else {
        why.push(format!("{} is taken", new.display()));
    }
    let untouched = have.player.is_empty() && match kind {
        ModKind::ShroudForge => r.extension.is_some()
            && std::fs::read_to_string(old.join("extended.mod.json")).ok().as_deref() == r.extension.as_deref(),
        _ => !sf_values_changed(dirs, &old, r),
    };
    if untouched {
        match remove_placement(game, receipts, &old) {
            Ok(()) => {
                rep.kept_files.push(format!("{tag}: Kiln removed its copy in {}, the mods folder of the ShroudForge backend used \
                    before ({}); nothing of yours was in it", old.display(), why.join("; ")));
                return;
            }
            Err(e) => why.push(e.message),
        }
    } else {
        why.push("your settings or files are in it".into());
    }
    // it stays: nothing runs it from there (ShroudForge's switch off, XHL-Core's ini set aside)
    let switched = match kind {
        ModKind::ShroudForge => crate::shroudforge::read_mod(&old).map(|m| m.enabled).map_err(|e| e.message)
            .and_then(|on| if on { switch_copy(game, receipts, &old, false).map_err(|e| e.message) } else { Ok(()) }),
        _ => switch_eml_copy(game, receipts, &old, false).map(|_| ()).map_err(|e| e.message),
    };
    if let Err(e) = switched { why.push(format!("it could not be switched off ({e})")); }
    if let Err(e) = park_plugin_ini(game, &old) { why.push(format!("its native-plugin.ini could not be set aside ({})", e.message)); }
    retain_off(rep, tag, &old, format!("{left}, and Kiln keeps it there switched off: {}. Move or remove it by hand with the game \
        closed", why.join("; ")), true);
}

/// Moves Kiln's copy `r` to `new` (nothing is there): the receipt at the new place is written first (a stop before the
/// move leaves a receipt naming nothing yet, which the next placement replaces), then the folder is moved without ever
/// replacing a name, then the old receipt goes.
#[cfg(feature = "sfi-scan")]
fn move_copy(game: &Path, receipts: &mut Vec<Placement>, r: &Placement, new: &Path) -> Result<()> {
    refuse_symlink_path(game, new)?;
    crate::durable::ensure_dir(new.parent().ok_or_else(|| Error::invalid("no mods folder"))?)?;
    let mut moved = r.clone();
    moved.path = new.to_path_buf();
    put_placement(game, receipts, &moved)?;
    if let Err(e) = rename_dir_no_replace(&r.path, new) {
        let next: Vec<Placement> = receipts.iter().filter(|x| x.path != new).cloned().collect();
        save_placements(game, &next)?;
        *receipts = next;
        return Err(e);
    }
    let next: Vec<Placement> = receipts.iter().filter(|x| !same_folder(&x.path, &r.path)).cloned().collect();
    save_placements(game, &next)?;
    *receipts = next;
    Ok(())
}

/// Renames a folder only while nothing has the new name, durably (Linux `renameat2(RENAME_NOREPLACE)`, macOS
/// `renamex_np(RENAME_EXCL)`, Windows `MoveFileExW` without `MOVEFILE_REPLACE_EXISTING`).
#[cfg(feature = "sfi-scan")]
fn rename_dir_no_replace(from: &Path, to: &Path) -> Result<()> {
    #[cfg(windows)]
    crate::durable::rename_dir(from, to)?;
    #[cfg(not(windows))]
    {
        match crate::sfi_plan::rename_no_replace(from, to) {
            Ok(true) => {}
            Ok(false) => return Err(Error::new(ErrorCode::AlreadyExists, format!("{}: there is something there", to.display()))),
            Err(e) => return Err(io_at(to, "moving to")(e)),
        }
        if let Some(p) = to.parent() { crate::durable::flush_dir(p)?; }
        if let Some(p) = from.parent().filter(|p| Some(*p) != to.parent()) { crate::durable::flush_dir(p)?; }
    }
    Ok(())
}

/// What a stop left in the publication of a copy ([`recover_publications`]), settled on `route`: the activation
/// journal's recovery (crate::sfi_activation) with the route its activation froze. The notes. Writes nothing in a game
/// Kiln placed no copy in.
#[cfg(feature = "sfi-scan")]
pub(crate) fn recover_placements(game_dir: &Path, route: &Route) -> Result<Vec<String>> {
    if std::fs::symlink_metadata(placements_file(game_dir)).is_err() && std::fs::symlink_metadata(journal_file(game_dir)).is_err()
        && std::fs::symlink_metadata(staging_file(game_dir)).is_err() {
        return Ok(Vec::new());
    }
    let _lock = engine_lock(game_dir, &game_dir.join("kiln/state"))?;
    let _scope = RouteScope::enter(route);
    let mut receipts = placements(game_dir)?;
    let mut notes = settle_first_copies(game_dir, &mut receipts, route)?;
    notes.extend(recover_publications(game_dir, &mut receipts, route)?);
    Ok(notes)
}

/// The first copies (nothing was at their path) an unfinished activation published before their receipts were written,
/// for [`recover_placements`]. [`recover_publications`] leaves such a folder to the player (main's rule: a folder without a
/// receipt is never adopted), so it would stay a package of the player's that Kiln never switches off or removes, which
/// Kiln's interpreter then runs. The activation journal knows its activation was placing copies, and the publication
/// record names the copy it published: when the folder is exactly that copy (its marker and the Library's files, nothing
/// added) it goes, as before the activation; when the mod wrote into it since, it is Kiln's copy with its receipt (as
/// recovery takes a replaced copy's publication). Anything else (another marker, a changed file, a link) stays.
#[cfg(feature = "sfi-scan")]
fn settle_first_copies(game: &Path, receipts: &mut Vec<Placement>, route: &Route) -> Result<Vec<String>> {
    let mut notes = Vec::new();
    for p in publications(game)? {
        if p.from.is_some() || p.parked.is_some() || receipts.iter().any(|r| same_folder(&r.path, &p.path))
            || validate_publication(game, &p, route).is_err() || !p.path.is_dir()
            || marker(&p.path).as_ref() != Some(&p.to.marker) || !holds_receipt(&p.path, &p.to) {
            continue;
        }
        let r = current_receipt(&p.path, &p.to);
        let exact = if r.game_folder {
            game_folder_changes(&p.path, &r).is_ok_and(|(s, a, c)| s.is_empty() && a.is_empty() && c.is_empty())
        } else {
            player_entries(&p.path, r.marker.kind, &r).ok().flatten().is_some_and(|v| v.is_empty())
        };
        if exact {
            remove_copy(game, &p.path, || Ok(()))?;
        } else {
            put_placement(game, receipts, &p.to)?;
            notes.push(format!("{}:{}: the copy an unfinished activation placed at {} is Kiln's again, with what the mod \
                wrote into it", p.to.marker.kind.as_str(), p.to.marker.id, p.path.display()));
        }
    }
    Ok(notes)
}

/// A temporary file of a marker write of Kiln's, at the top of a folder: `<marker>.tmp` ([`crate::util::write_atomic`],
/// what a write that failed before its rename left) or `.<marker>.<hex>.kiln-tmp` ([`crate::util::write_atomic_exclusive`]).
/// Never the player's: not part of a folder's inventory, and [`adopt`] clears it.
fn marker_temp(rel: &str) -> bool {
    !rel.contains('/') && (rel == format!("{MARKER}.tmp") || (rel.starts_with(&format!(".{MARKER}.")) && rel.ends_with(".kiln-tmp")))
}

fn placement_files(root: &Path, kind: ModKind) -> Result<std::collections::BTreeMap<String, String>> {
    fn walk(root: &Path, dir: &Path, kind: ModKind, out: &mut std::collections::BTreeMap<String, String>) -> Result<()> {
        refuse_symlink_path(root, dir)?;
        for entry in std::fs::read_dir(dir).map_err(io_at(dir, "reading"))? {
            let entry = entry?;
            let path = entry.path();
            refuse_symlink_path(root, &path)?;
            let rel = path.strip_prefix(root).expect("tree child").to_str()
                .ok_or_else(|| Error::invalid("non-Unicode placed mod path"))?.replace('\\', "/");
            if rel == MARKER || marker_temp(&rel) { continue; }
            if entry.file_type()?.is_dir() {
                // Keep empty and newly added directories in the ownership inventory too.
                out.insert(format!("{rel}/"), String::new());
                walk(root, &path, kind, out)?;
            } else if entry.file_type()?.is_file() {
                let hash = if rel == "extended.mod.json" { extension_hash(root, &path, kind)? } else { crate::hash::sha256_file(&path)?.0 };
                out.insert(rel, hash);
            } else {
                return Err(Error::new(ErrorCode::Refused, format!("{}: not a regular file", path.display())));
            }
        }
        Ok(())
    }
    let mut files = std::collections::BTreeMap::new();
    walk(root, root, kind, &mut files)?;
    Ok(files)
}

/// The inventory hash of a copy's `extended.mod.json` ([`placement_files`]): ShroudForge's file of a ShroudForge mod,
/// and of an EML mod (ShroudForge runs those from its mods folder too, by the same switch), without its switch and
/// settings, which are the player's to change. An EML mod's file that is no JSON object is hashed as it is (kiln-eml
/// and EML do not read it; ShroudForge refuses it).
fn extension_hash(root: &Path, path: &Path, kind: ModKind) -> Result<String> {
    let doc = match kind {
        ModKind::ShroudForge => Some(read_json_checked(root, path)?.ok_or_else(|| Error::invalid("missing SF extension"))?),
        ModKind::Eml => read_json_checked(root, path).ok().flatten().filter(serde_json::Value::is_object),
        _ => None,
    };
    let Some(mut doc) = doc else { return Ok(crate::hash::sha256_file(path)?.0) };
    let obj = doc.as_object_mut().ok_or_else(|| Error::invalid("SF extension must be an object"))?;
    obj.remove("enabled");
    obj.remove("settings");
    Ok(crate::hash::sha256_hex(&serde_json::to_vec(&doc)?))
}

/// [`extension_hash`] of a copy's `extended.mod.json` as it was before ShroudForge's own Modloader wrote it. Its in-game
/// menu (a setting saved, the switch flipped) adds `targets` with ShroudForge's default when the file has none:
/// ["client"], or ["client", "server"] for launcher EML (kiln-shroudforge modloader update_mod_configuration.rs,
/// `prepare_existing_extension`). That default is what ShroudForge reads from a file without `targets`, so the file
/// still says what Kiln placed. None: the file holds no `targets` equal to that default (or is no JSON object).
fn extension_hash_untargeted(root: &Path, path: &Path, kind: ModKind) -> Option<String> {
    if !matches!(kind, ModKind::ShroudForge | ModKind::Eml) { return None; }
    let mut doc = read_json_checked(root, path).ok().flatten()?;
    let obj = doc.as_object_mut()?;
    let eml = obj.get("launcher").and_then(|l| l.as_str()) == Some("EML");
    let default = if eml { serde_json::json!(["client", "server"]) } else { serde_json::json!(["client"]) };
    if obj.get("targets") != Some(&default) { return None; }
    obj.remove("targets");
    obj.remove("enabled");
    obj.remove("settings");
    Some(crate::hash::sha256_hex(&serde_json::to_vec(&doc).ok()?))
}

/// An EML copy's receipt as [`placement_files`] lists it now. Before ShroudForge's switch was part of Kiln's EML copies
/// (0.2.0-dev.24), a receipt listed a shipped `extended.mod.json` by the file's own hash; while the file is still the one
/// Kiln placed, that entry means the same, and Kiln's bytes are its proof ([`Placement::extension`]).
fn current_receipt(dst: &Path, r: &Placement) -> Placement {
    const EXT: &str = "extended.mod.json";
    let path = dst.join(EXT);
    if r.marker.kind != ModKind::Eml || r.extension.is_some() { return r.clone(); }
    let Some(listed) = r.files.get(EXT) else { return r.clone() };
    if crate::hash::sha256_file(&path).ok().map(|h| h.0).as_ref() != Some(listed) { return r.clone(); }
    let (Ok(hash), Ok(text)) = (extension_hash(dst, &path, ModKind::Eml), std::fs::read_to_string(&path)) else { return r.clone() };
    let mut r = r.clone();
    r.files.insert(EXT.into(), hash);
    r.extension = Some(text);
    r
}

/// `text` is ShroudForge's switch for an EML package and nothing of the player's: a JSON object with `launcher: "EML"`,
/// `schemaVersion` 1 and a boolean `enabled`, beside at most what ShroudForge's own `ensure_eml_extension` writes with
/// its defaults (`$schema`, `targets` ["client", "server"], an empty `settings`). The workaround posted on Nexus for
/// 0.2.0-dev.28, which had players put `{"schemaVersion":1,"enabled":true,"launcher":"EML"}` by hand into Kiln's
/// game-folder copies that Kiln left without the switch, makes one.
fn bare_eml_switch(text: &str) -> bool {
    let Ok(serde_json::Value::Object(o)) = serde_json::from_str::<serde_json::Value>(text) else { return false };
    o.get("launcher").and_then(|v| v.as_str()) == Some("EML")
        && o.get("schemaVersion").and_then(|v| v.as_f64()) == Some(1.0)
        && o.get("enabled").is_some_and(serde_json::Value::is_boolean)
        && o.iter().all(|(k, v)| match k.as_str() {
            "launcher" | "schemaVersion" | "enabled" | "$schema" => true,
            "targets" => *v == serde_json::json!(["client", "server"]),
            "settings" => v.as_object().is_some_and(|m| m.is_empty()),
            _ => false,
        })
}

/// The `extended.mod.json` in Kiln's EML copy `dst` is a switch Kiln did not write but takes as its own: its receipt
/// (`r`, as [`current_receipt`] reads it) records no such file, and the file is ShroudForge's switch and nothing more
/// ([`bare_eml_switch`]). It is the file Kiln writes there itself, so it is no setting of the player's: not carried to the
/// next version, not set aside when the mod stops, and the next switch Kiln sets records it ([`switch_eml_copy`]).
fn adopted_switch(dst: &Path, r: &Placement) -> bool {
    const EXT: &str = "extended.mod.json";
    r.marker.kind == ModKind::Eml && r.extension.is_none() && !r.files.contains_key(EXT)
        && std::fs::read_to_string(dst.join(EXT)).is_ok_and(|t| bare_eml_switch(&t))
}

/// The settings of a ShroudForge `extended.mod.json` text by key (`settings.<key>`: its metadata and, with `values`, its
/// value; a shorthand value counts as a value); None when it is no JSON object.
fn sf_settings_in(text: &str, values: bool) -> Option<std::collections::BTreeMap<String, serde_json::Value>> {
    let doc = crate::jsonc::parse(text.trim_start_matches('\u{feff}')).ok().filter(serde_json::Value::is_object)?;
    Some(doc.get("settings").and_then(|s| s.as_object()).into_iter().flatten().map(|(k, e)| {
        let mut e = e.clone();
        if !values {
            match e.as_object_mut() {
                Some(o) => { o.remove("value"); }
                None => e = serde_json::Value::Null,
            }
        }
        (k.clone(), e)
    }).collect())
}

/// Whether the ShroudForge settings (`extended.mod.json` `settings`) of Kiln's EML copy `dst` are not the ones Kiln
/// placed: their values and metadata, or with `values` false their metadata only. A receipt that records Kiln's own
/// file tells ([`Placement::extension`]). An older one that lists the file without it (an earlier 0.2.0-dev.24 placed
/// the copy while ShroudForge did not run it) is compared with the Library's file, the one Kiln copied; a file whose
/// Library entry cannot be read counts as changed. `dirs`: Kiln's data dir.
fn sf_settings_changed(dirs: &DataDirs, dst: &Path, r: &Placement, values: bool) -> bool {
    const EXT: &str = "extended.mod.json";
    let Ok(now) = std::fs::read_to_string(dst.join(EXT)) else { return false };
    let placed = match placed_extension(dirs, dst, r) {
        Ok(Some(placed)) => placed,
        Ok(None) => return false,
        Err(()) => return true,
    };
    sf_settings_in(&now, values) != sf_settings_in(&placed, values)
}

/// The `extended.mod.json` text Kiln placed in its copy `dst` (receipt `r`), as [`sf_settings_changed`] compares with:
/// the receipt's record of Kiln's own file, or for an older EML receipt that lists the file without it the Library's
/// file. Ok(None): Kiln placed no such file. Err: it cannot be told (that Library entry cannot be read).
fn placed_extension(dirs: &DataDirs, dst: &Path, r: &Placement) -> std::result::Result<Option<String>, ()> {
    const EXT: &str = "extended.mod.json";
    match current_receipt(dst, r).extension {
        Some(placed) => Ok(Some(placed)),
        None if r.files.contains_key(EXT) => {
            let m = &r.marker;
            let library = crate::library::path_of(dirs, &crate::library::LibraryRef {
                kind: m.kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() });
            library.ok().and_then(|l| std::fs::read_to_string(l.join(EXT)).ok()).map(Some).ok_or(())
        }
        None => Ok(None),
    }
}

/// A copy of Kiln's whose ShroudForge setting values are the player's and that nothing runs ([`kept_sf_values`]).
pub(crate) struct KeptSfValues {
    /// The copy's folder.
    pub copy: PathBuf,
    /// The `extended.mod.json` text Kiln placed there ([`placed_extension`]): its `settings` are the ones to put back.
    pub placed: String,
}

/// Holds activation out of a settings removal, from discovery and ownership checks through the backup and reset.
/// Lock even before a receipt exists: activation may still be writing its first one.
pub(crate) fn kept_sf_values_lock(game: &Path) -> Result<std::fs::File> {
    engine_lock(game, &game.join("kiln/state"))
}

/// The copies of `kind`/`id` (a ShroudForge mod, or an EML mod ShroudForge reads) that Kiln keeps switched off in
/// `game` as the holders of the player's ShroudForge values: a ShroudForge copy the profile no longer lists, or an EML
/// copy [`keep_sf_values`] kept. Each is Kiln's by its receipt and marker ([`owned`]), in its engine's folder, with its
/// switch off, and its settings are not the ones Kiln placed. For "Remove its settings too" ([`crate::mod_settings`]);
/// nothing is written. Copies that hold such values but are left alone (the switch is on, ownership or the placed
/// values cannot be told) are a sentence each in `notes`.
pub(crate) fn kept_sf_values(dirs: &DataDirs, game: &Path, kind: ModKind, id: &str, notes: &mut Vec<String>) -> Vec<KeptSfValues> {
    const EXT: &str = "extended.mod.json";
    if !matches!(kind, ModKind::ShroudForge | ModKind::Eml)
        || !std::fs::symlink_metadata(placements_file(game)).is_ok_and(|m| m.is_file()) { return Vec::new(); }
    let receipts = match placements(game) {
        Ok(r) => r,
        Err(e) => {
            notes.push(format!("ShroudForge settings in Kiln's copies in {} stay: its placement record cannot be read ({})", game.display(), e.message));
            return Vec::new();
        }
    };
    let route = crate::sfi_routing::route_of(game);
    let mut out = Vec::new();
    for r in receipts.iter().filter(|r| r.marker.kind == kind && r.marker.id == id) {
        let dst = &r.path;
        if check_placement_path(game, r, &route).is_err() && !other_route_folder(game, r, &route) { continue; }
        if refuse_symlink_path(game, &dst.join(EXT)).is_err() || !std::fs::symlink_metadata(dst.join(EXT)).is_ok_and(|m| m.is_file()) { continue; }
        let stays = |why: &str| format!("{}: its ShroudForge settings (extended.mod.json) stay: {why}", dst.display());
        let Ok(now) = std::fs::read_to_string(dst.join(EXT)) else { continue };
        let placed = match placed_extension(dirs, dst, r) {
            Ok(Some(placed)) => placed,
            Ok(None) => {
                if sf_settings_in(&now, true).is_some_and(|s| !s.is_empty()) {
                    notes.push(stays("Kiln has no record of the values it placed there"));
                }
                continue;
            },
            Err(()) => {
                notes.push(stays("Kiln has no record of the values it placed there"));
                continue;
            }
        };
        if sf_settings_in(&now, true) == sf_settings_in(&placed, true) { continue; }
        match owned(game, &receipts, dst, kind, id) {
            Ok(Some(_)) => {}
            Ok(None) | Err(_) => {
                notes.push(stays("Kiln cannot verify the folder is still its copy"));
                continue;
            }
        }
        match crate::shroudforge::read_mod(dst) {
            Ok(m) if !m.enabled => out.push(KeptSfValues { copy: dst.clone(), placed }),
            Ok(_) => notes.push(stays("ShroudForge's switch is on there, so the game may use them")),
            Err(e) => notes.push(stays(&format!("ShroudForge's file cannot be read ({})", reason_at(dst, e.message)))),
        }
    }
    out
}

/// Puts the ShroudForge settings Kiln placed (`placed`, [`KeptSfValues::placed`]) back into its copy `copy` in `game`,
/// leaving the switch as it is ([`crate::shroudforge::put_back_settings`]). The caller holds [`kept_sf_values_lock`]
/// from before [`kept_sf_values`] through the backup and this write. Refused when the switch was turned on since that
/// check (by another writer that does not use Kiln's lock). Ok(false): they were those already.
pub(crate) fn put_back_sf_values(game: &Path, copy: &Path, placed: &str) -> Result<bool> {
    refuse_symlink_path(game, &copy.join("extended.mod.json"))?;
    if crate::shroudforge::read_mod(copy)?.enabled {
        return Err(Error::new(ErrorCode::Conflict, "ShroudForge's switch is on there now, so the game may use them"));
    }
    crate::shroudforge::put_back_settings(copy, placed)
}

/// Kiln's EML copy `dst` holds ShroudForge settings that are not the ones Kiln placed ([`sf_settings_changed`]): values
/// the player changed in the game or Kiln carried from an earlier version, or metadata the player edited by hand. They
/// are the player's (the receipt lists the file without them).
fn sf_values_changed(dirs: &DataDirs, dst: &Path, r: &Placement) -> bool {
    sf_settings_changed(dirs, dst, r, true)
}

/// The player's files of Kiln's EML copy `dst` to carry to its next version (`player`), with its `extended.mod.json`
/// when the player edited a setting's metadata there: the values go over by themselves (the caller's `kept`), and a
/// file the new version ships itself goes to [`kept_dir`] rather than being overwritten ([`carry_in`]).
fn with_edited_extension(dirs: &DataDirs, dst: &Path, receipt: &Placement, mut player: Vec<String>) -> Vec<String> {
    const EXT: &str = "extended.mod.json";
    if receipt.marker.kind == ModKind::Eml && !player.iter().any(|p| p == EXT) && sf_settings_changed(dirs, dst, receipt, false) {
        player.push(EXT.into());
    }
    player
}

/// Sets ShroudForge's switch of Kiln's EML copy `dst` (in ShroudForge's mods folder) to `on`, writing the file
/// ShroudForge's own `ensure_eml_extension` writes when the copy has none (an older Kiln placed it without). The receipt
/// advances with Kiln's own write when it recorded the file as it is now, or the copy had none: the file is part of what
/// Kiln placed. A file holding the player's changes gets the switch and keeps its earlier record, as a ShroudForge
/// mod's does ([`switch_copy`]). Ok(true) when the file changed.
fn switch_eml_copy(game: &Path, receipts: &mut Vec<Placement>, dst: &Path, on: bool) -> Result<bool> {
    let ext = dst.join("extended.mod.json");
    refuse_symlink_path(game, &dst.join("extended.mod.json.tmp"))?;
    refuse_symlink_path(game, &ext)?;
    let m = crate::shroudforge::read_mod(dst)?;
    let write = !(m.extended && m.enabled == on && m.repair.is_empty());
    let index = receipts.iter().position(|r| same_folder(&r.path, &dst));
    // a switch made by hand that Kiln takes as its own is recorded even when it already says `on`
    let adopt = m.extended && index.is_some_and(|i| adopted_switch(dst, &current_receipt(dst, &receipts[i])));
    if !write && !adopt { return Ok(false); }
    let before = if m.extended { Some(std::fs::read_to_string(&ext).map_err(io_at(&ext, "reading"))?) } else { None };
    let ours = index.map(|i| current_receipt(dst, &receipts[i])).filter(|r| match &before {
        Some(text) => r.extension.as_deref() == Some(text.as_str()) || adopt,
        None => !r.files.contains_key("extended.mod.json"),
    });
    if write { crate::shroudforge::set_enabled(dst, on)?; }
    if let (Some(i), Some(mut receipt)) = (index, ours) {
        let mut next = receipts.clone();
        let saved = (|| {
            receipt.files.insert("extended.mod.json".into(), extension_hash(dst, &ext, ModKind::Eml)?);
            receipt.extension = Some(std::fs::read_to_string(&ext).map_err(io_at(&ext, "reading"))?);
            next[i] = receipt;
            save_placements(game, &next)
        })();
        if let Err(e) = saved {
            let back = match &before {
                _ if !write => Ok(()),
                Some(text) => crate::util::write_atomic_exclusive(&ext, text.as_bytes()),
                None => std::fs::remove_file(&ext).map_err(io_at(&ext, "removing")),
            };
            if let Err(back) = back {
                return Err(Error::new(e.code, format!("{}; the previous ShroudForge switch could not be restored: {}", e.message, back.message)));
            }
            return Err(e);
        }
        *receipts = next;
    }
    Ok(write)
}

/// [`switch_eml_copy`] for a copy activation keeps or has just placed: a copy whose switch changed is in
/// [`PlaceReport::switched`]; one that cannot be switched (ShroudForge cannot read the package, a write failed) does not
/// run under ShroudForge, and the result says so.
fn switch_on_eml_copy(game: &Path, receipts: &mut Vec<Placement>, rep: &mut PlaceReport, tag: String, dst: &Path) {
    match switch_eml_copy(game, receipts, dst, true) {
        Ok(true) => rep.switched.push(tag),
        Ok(false) => {}
        Err(e) => rep.warnings.push(format!("{tag}: ShroudForge's switch in {} could not be turned on ({}), so ShroudForge does not run it",
            dst.display(), reason_at(dst, e.message))),
    }
}

/// A copy of an EML mod the profile no longer runs that holds the player's ShroudForge settings ([`sf_values_changed`]):
/// it stays where it is, switched off in ShroudForge's file so ShroudForge does not run it either, and the result says
/// why. Some(()) when it was kept so.
fn keep_sf_values(dirs: &DataDirs, game: &Path, receipts: &mut Vec<Placement>, rep: &mut PlaceReport, tag: String, dst: &Path) -> Option<()> {
    if !sf_values_changed(dirs, dst, receipts.iter().find(|r| same_folder(&r.path, &dst))?) { return None; }
    let off = match switch_eml_copy(game, receipts, dst, false) {
        Ok(_) => "Kiln switched it off in ShroudForge's settings".to_string(),
        Err(e) => format!("Kiln could not switch it off in ShroudForge's settings ({}), so ShroudForge may still run it", reason_at(dst, e.message)),
    };
    // (a game-folder copy that is an XHL-Core plugin never gets here: it goes, its values wait with its settings)
    let xhl = if has_xhl_plugin_ini(dst) { format!(" {XHL_LOADS}, so the mod may still run from there.") } else { String::new() };
    retain_off(rep, tag, dst, format!("its ShroudForge settings (extended.mod.json) were changed since Kiln placed it (values set in the game, or an edit), so Kiln keeps the folder and {off}. \
        Switch the mod on in the profile to use them again, or remove the folder by hand to drop them.{xhl}"), true);
    Some(())
}

/// What a placed copy holds beyond the library copy its receipt lists: the files and folders the mod or the player
/// added (`<rel>` for a file, `<rel>/` for a folder) and the kind's [`settings_files`] that changed, in path order (a
/// folder before what is in it). None: a file of the library copy changed or went missing (not a settings file).
/// `now` and `listed` are file inventories (relative path to content hash; `<rel>/` with "" for folders).
pub(crate) fn player_entries_of(now: std::collections::BTreeMap<String, String>, listed: &std::collections::BTreeMap<String, String>,
                                kind: ModKind) -> Option<Vec<String>> {
    player_entries_with(now, listed, |rel| is_settings_file(kind, rel))
}

/// [`player_entries_of`], with `setting` saying which listed files may differ (the player's settings).
fn player_entries_with(now: std::collections::BTreeMap<String, String>, listed: &std::collections::BTreeMap<String, String>,
                       setting: impl Fn(&str) -> bool) -> Option<Vec<String>> {
    for (rel, hash) in listed {
        if now.get(rel) != Some(hash) && !setting(rel) {
            return None;
        }
    }
    Some(now.into_iter().filter(|(rel, hash)| listed.get(rel) != Some(hash)).map(|(rel, _)| rel).collect())
}

fn player_entries(dst: &Path, kind: ModKind, receipt: &Placement) -> Result<Option<Vec<String>>> {
    const EXT: &str = "extended.mod.json";
    let mut now = placement_files(dst, kind)?;
    // ShroudForge's own menu wrote the file and added its default `targets`: still the file Kiln placed
    if let (Some(listed), Some(hash)) = (receipt.files.get(EXT), now.get(EXT))
        && listed != hash
        && extension_hash_untargeted(dst, &dst.join(EXT), kind).as_ref() == Some(listed)
    {
        now.insert(EXT.into(), listed.clone());
    }
    if kind != ModKind::ShroudForge { return Ok(player_entries_of(now, &receipt.files, kind)); }
    // A ShroudForge mod that is an XHL-Core plugin too (Building Tools for ShroudForge). Its ini set aside while the mod
    // is off ([`park_plugin_ini`]) is the copy's ini, under its own name, while no other ini is there.
    let parked: Vec<String> = now.keys().filter(|k| !k.contains('/') && parked_ini_name(k).is_some()).cloned().collect();
    let mut ini_at = None;
    if let [one] = parked.as_slice() && !now.keys().any(|k| k.eq_ignore_ascii_case(XHL_PLUGIN_INI)) {
        let hash = now.remove(one).expect("listed");
        now.insert(parked_ini_name(one).expect("a set-aside ini").to_string(), hash);
        ini_at = Some(one.clone());
    }
    // That ini changed since Kiln placed it is the plugin's settings file (the XHL plugins keep their settings in it)
    // while it still names a DLL Kiln placed there, unchanged, as for a game-folder copy ([`plugin_ini_is_setting`]).
    let ini_setting = receipt.files.keys().find(|rel| rel.eq_ignore_ascii_case(XHL_PLUGIN_INI)
        && now.get(*rel).is_some_and(|h| Some(h) != receipt.files.get(*rel))
        && plugin_ini_names_placed_dll(&dst.join(ini_at.as_deref().unwrap_or(rel.as_str())), receipt, &now)).cloned();
    Ok(player_entries_with(now, &receipt.files, |rel| is_settings_file(kind, rel) || ini_setting.as_deref() == Some(rel)))
}

/// A copy [`place`] made, as its receipt says, with what the mod wrote into it since ([`player_entries`]).
#[derive(Clone)]
struct Owned {
    receipt: Placement,
    player: Vec<String>,
}

/// `game` is the managed root `dst` lies under. A copy is Kiln's when its receipt and marker match and every library
/// file is unchanged (settings files excepted); what the mod added is the player's and does not change that.
fn owned(game: &Path, entries: &[Placement], dst: &Path, kind: ModKind, id: &str) -> Result<Option<Owned>> {
    refuse_symlink_path(game, dst)?;
    if !dst.exists() { return Ok(None); }
    let Some(receipt) = entries.iter().find(|r| same_folder(&r.path, &dst) && r.marker.kind == kind && r.marker.id == id) else { return Ok(None) };
    let receipt = &current_receipt(dst, receipt);
    let valid = receipt.marker.format == 1 && crate::manifest::is_mod_id(&receipt.marker.id)
        && marker(dst).as_ref() == Some(&receipt.marker);
    let player = if valid { player_entries(dst, kind, receipt)? } else { None };
    let Some(player) = player else {
        return Err(Error::new(ErrorCode::Refused, format!("{}: managed copy changed; refusing to replace or remove player files", dst.display())));
    };
    Ok(Some(Owned { receipt: receipt.clone(), player }))
}

/// `<game>/kiln/kept-mod-files/<kind>/<id>`.
pub(crate) fn kept_dir(game: &Path, kind: ModKind, id: &str) -> PathBuf {
    game.join(KEPT_MOD_FILES).join(kind.as_str()).join(id)
}

/// The file entries of [`player_entries`] (folders only matter through the files in them, and empty ones are dropped).
fn file_entries(entries: &[String]) -> impl Iterator<Item = &String> {
    entries.iter().filter(|e| !e.ends_with('/'))
}

/// "settings.json, notes.txt and 3 more".
fn some_names(files: &[String]) -> String {
    let shown: Vec<&str> = files.iter().take(3).map(String::as_str).collect();
    match files.len() {
        0 => String::new(),
        n if n <= 3 => shown.join(", "),
        n => format!("{} and {} more", shown.join(", "), n - 3),
    }
}

/// Never discard a previous retained value, including a directory where the newer mod wrote a file (or vice versa).
/// Keep both beside each other; the latest uses the original name. These backups are ordinary player files too.
fn park_kept(game: &Path, path: &Path) -> Result<()> {
    refuse_symlink_path(game, path)?;
    let name = path.file_name().ok_or_else(|| Error::invalid("no kept file name"))?.to_string_lossy();
    for n in 1..=1000 {
        let backup = path.with_file_name(format!("{name}.kept-{n}"));
        refuse_symlink_path(game, &backup)?;
        if !backup.exists() {
            return std::fs::rename(path, &backup).map_err(io_at(path, "keeping earlier player file"));
        }
    }
    Err(Error::new(ErrorCode::Refused, "too many earlier retained files; no player files were removed"))
}

/// Copies the player's `entries` from `from` into `to` (both under `game`). Only a staged Library copy may be
/// overwritten. When retaining files, conflicting earlier player data is parked as `.kept-N`, never deleted.
fn copy_entries(game: &Path, from: &Path, to: &Path, entries: &[&String], retaining: bool) -> Result<()> {
    for rel in entries {
        let src = from.join(rel.as_str());
        refuse_symlink_path(game, &src)?;
        // Inspect parents first: checking the full path through an existing file would fail with NotADirectory.
        let mut parent = to.to_path_buf();
        refuse_symlink_path(game, &parent)?;
        for part in Path::new(rel).parent().into_iter().flat_map(Path::components) {
            parent.push(part);
            refuse_symlink_path(game, &parent)?;
            if retaining && parent.is_file() { park_kept(game, &parent)?; }
        }
        std::fs::create_dir_all(&parent).map_err(io_at(&parent, "creating"))?;
        let dst = to.join(rel.as_str());
        refuse_symlink_path(game, &dst)?;
        if retaining && dst.exists() {
            if dst.is_file() && crate::hash::sha256_file(&src)?.0 == crate::hash::sha256_file(&dst)?.0 { continue; }
            park_kept(game, &dst)?;
        }
        // carry_in excludes staged directory/file collisions; never remove a directory to copy one file over it.
        std::fs::copy(&src, &dst).map_err(io_at(&src, "keeping"))?;
    }
    Ok(())
}

/// [`copy_entries`] (retaining) into a folder where the player's files wait while the copy they come from goes (the
/// settings stash, [`kept_dir`]): the folder is made durably, then each file and every folder name in it is flushed, so
/// a stop right after the copy is removed loses none of them. An error: the caller keeps the copy.
fn keep_entries_durably(game: &Path, from: &Path, to: &Path, entries: &[&String]) -> Result<()> {
    refuse_symlink_path(game, to)?;
    crate::durable::ensure_dir(to)?;
    copy_entries(game, from, to, entries, true)?;
    for rel in entries { crate::durable::flush_file(&to.join(rel.as_str()))?; }
    crate::durable::flush_tree(to)
}

/// Before Kiln removes its copy `dst`: the files the mod wrote there go to [`kept_dir`], durably. A conflicting earlier
/// retained file or directory is parked as `.kept-N`; neither value is discarded. Returns the sentence for [`PlaceReport::kept_files`], if any.
pub(crate) fn keep_player_files(game: &Path, dst: &Path, kind: ModKind, id: &str, player: &[String]) -> Result<Option<String>> {
    let files: Vec<&String> = file_entries(player).collect();
    if files.is_empty() { return Ok(None); }
    let kept = kept_dir(game, kind, id);
    keep_entries_durably(game, dst, &kept, &files)?;
    let names: Vec<String> = files.iter().map(|s| s.to_string()).collect();
    Ok(Some(format!("{}:{id}: kept {} the mod wrote ({}) in {KEPT_MOD_FILES}/{}/{id}; they go back when the mod is placed again",
        kind.as_str(), if names.len() == 1 { "1 file" } else { "the files" }, some_names(&names), kind.as_str())))
}

/// Player files for a new copy: from the copy it replaces, or from [`kept_dir`] when there is no copy.
pub(crate) struct Carry<'a> {
    pub(crate) from: &'a Path,
    pub(crate) entries: Vec<String>,
    /// `from` is the kept folder: the files that went back are removed from it.
    pub(crate) from_kept: bool,
}

/// What [`carry_in`] did: the files that went into the new copy and the ones left in (or moved to) the kept folder.
pub(crate) struct Carried {
    back: Vec<String>,
    aside: Vec<String>,
    /// Of `aside`: XHL-Core inis held back because they name a DLL the new copy does not have.
    held: Vec<String>,
}

/// Copies the player's files of `c` over a staged new copy of `kind`/`id` (staged under `game`). A file the new copy
/// ships under the same name stays the library's (unless it is a settings file): the player's goes to [`kept_dir`]. So
/// does XHL-Core's ini naming a DLL the new copy does not have, whether it ships an ini or not ([`hold_back_plugin_ini`]).
pub(crate) fn carry_in(game: &Path, kind: ModKind, id: &str, c: &Carry, staged: &Path) -> Result<Carried> {
    let (mut back, mut aside, mut held) = (Vec::new(), Vec::new(), Vec::new());
    for rel in file_entries(&c.entries) {
        let to = staged.join(rel);
        // the library's own file, or a library file where a folder of the path would be, keeps that path
        let blocked = rel.match_indices('/').any(|(i, _)| staged.join(&rel[..i]).is_file());
        let dangling = rel.eq_ignore_ascii_case(XHL_PLUGIN_INI) && std::fs::read(c.from.join(rel)).ok().and_then(|b| xhl_ini_dll(&b))
            .is_some_and(|dll| !has_file_any_case(staged, &dll));
        // a ShroudForge copy's XHL-Core ini is among the player's files only as its plugin's settings ([`player_entries`]):
        // the new version gets it, as a game-folder copy does, unless that version ships its ini under another spelling.
        // On a Linux folder that would be a second ini (Wine's XHL-Core reads one of them by chance, and Kiln can set
        // neither aside while the mod is off): the player's then waits in the kept folder, as for a file it ships.
        let sf_ini = kind == ModKind::ShroudForge && rel.eq_ignore_ascii_case(XHL_PLUGIN_INI);
        let respelt = sf_ini && !to.is_file() && has_file_any_case(staged, rel);
        let setting = is_settings_file(kind, rel) || sf_ini;
        if blocked || to.is_dir() || dangling || respelt || (to.is_file() && !setting) {
            if dangling { held.push(rel.clone()); }
            aside.push(rel.clone());
        } else {
            back.push(rel.clone());
        }
    }
    copy_entries(game, c.from, staged, &back.iter().collect::<Vec<_>>(), false)?;
    // a file the new version ships itself: the player's goes to the kept folder (already there when it came from it)
    if !aside.is_empty() && !c.from_kept {
        keep_entries_durably(game, c.from, &kept_dir(game, kind, id), &aside.iter().collect::<Vec<_>>())?;
    }
    Ok(Carried { back, aside, held })
}

/// After the new copy `dst` is in place: the files that went back leave the kept folder, each only while the kept
/// file still holds the bytes the copy now has (a value edited there meanwhile stays). The sentence for
/// [`PlaceReport::kept_files`], if any (files carried from the old copy need none).
pub(crate) fn carried(game: &Path, kind: ModKind, id: &str, c: &Carry, done: &Carried, dst: &Path) -> Result<Option<String>> {
    let kind = kind.as_str();
    let files = |n: usize| if n == 1 { "1 file" } else { "the files" };
    let mut said = Vec::new();
    if c.from_kept && !done.back.is_empty() {
        let mut same = Vec::new();
        for rel in &done.back {
            let (kept, placed) = (c.from.join(rel), dst.join(rel));
            refuse_symlink_path(game, &kept)?;
            refuse_symlink_path(game, &placed)?;
            if kept.is_file() && placed.is_file() && crate::hash::sha256_file(&kept)?.0 == crate::hash::sha256_file(&placed)?.0 {
                same.push(rel.clone());
            }
        }
        prune_kept(game, c.from, &same)?;
        said.push(format!("put back {} the mod wrote earlier ({}) from {KEPT_MOD_FILES}/{kind}/{id}", files(done.back.len()),
            some_names(&done.back)));
    }
    let shipped: Vec<String> = done.aside.iter().filter(|f| !done.held.contains(f)).cloned().collect();
    if !shipped.is_empty() {
        said.push(format!("kept {} the mod wrote ({}) in {KEPT_MOD_FILES}/{kind}/{id}: this version ships its own file of that name",
            files(shipped.len()), some_names(&shipped)));
    }
    if !done.held.is_empty() {
        said.push(format!("kept {} ({}) in {KEPT_MOD_FILES}/{kind}/{id}: it names a DLL this version does not have, so it stays \
            out of this version", files(done.held.len()), some_names(&done.held)));
    }
    Ok((!said.is_empty()).then(|| format!("{kind}:{id}: {}", said.join("; "))))
}

/// `name.kept-N`: an earlier value [`park_kept`] set aside. It is a recovery copy, never a file the mod wrote.
fn is_parked(rel: &str) -> bool {
    rel.rsplit_once(".kept-").is_some_and(|(_, n)| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))
}

/// The kept files of `kind`/`id` (None: nothing kept). Parked `.kept-N` values stay where they are.
pub(crate) fn kept_carry<'a>(game: &Path, kept: &'a Path, kind: ModKind) -> Result<Option<Carry<'a>>> {
    refuse_symlink_path(game, kept)?;
    if !kept.is_dir() { return Ok(None); }
    let entries: Vec<String> = placement_files(kept, kind)?.into_keys()
        .filter(|e| !e.ends_with('/') && !Path::new(e).components().any(|c| is_parked(&c.as_os_str().to_string_lossy()))).collect();
    Ok((!entries.is_empty()).then_some(Carry { from: kept, entries, from_kept: true }))
}

/// Removes the restored `files` from the kept folder, then the folders left empty up to `<game>/kiln/kept-mod-files`.
/// Callers pass only files whose bytes they proved went back.
fn prune_kept(game: &Path, kept: &Path, files: &[String]) -> Result<()> {
    for rel in files {
        let p = kept.join(rel);
        refuse_symlink_path(game, &p)?;
        if p.is_file() { std::fs::remove_file(&p).map_err(io_at(&p, "removing"))?; }
    }
    let stop = game.join(KEPT_MOD_FILES);
    fn prune(dir: &Path) -> bool {
        let mut empty = true;
        for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
            let p = e.path();
            if e.file_type().is_ok_and(|t| t.is_dir()) && prune(&p) { let _ = std::fs::remove_dir(&p); } else { empty = false; }
        }
        empty
    }
    if prune(kept) { let _ = std::fs::remove_dir(kept); }
    let mut up = kept.parent();
    while let Some(d) = up.filter(|d| d.starts_with(&stop)) {
        if std::fs::remove_dir(d).is_err() { break; }
        up = d.parent();
    }
    Ok(())
}

// A failed rollback must leave recoverable bytes on disk, even if the destination was replaced concurrently.
pub(crate) fn preserve_recovery(tmp: crate::library::TempDir, error: Error) -> Error {
    let recovery = tmp.path().to_path_buf();
    std::mem::forget(tmp);
    error.with_detail(serde_json::json!({ "recovery": recovery }))
}

/// The folders links are refused from when a mod is copied from the Library into a game folder.
#[derive(Clone, Copy)]
struct Roots<'a> {
    /// Kiln's data dir (the Library entry is below it).
    data: &'a Path,
    /// The game folder (the destination is below it).
    game: &'a Path,
    route: &'a Route,
}

/// Stage the entire replacement first, then rename the old copy aside; restore it if publication fails.
/// `carry`: the player's files for the new copy (see [`Carry`]). They are copied over the staged library copy after its
/// receipt is taken, so the next placement sees them as the player's again. A file the library copy ships under the
/// same name stays the library's (unless it is a settings file): the player's goes to [`kept_dir`]. Returns the
/// sentence for [`PlaceReport::kept_files`], if any, and the [`PlaceReport::warnings`] (ShroudForge settings the new
/// version refuses: it starts with its own default for them).
#[allow(clippy::too_many_arguments)]
fn copy_in(roots: Roots, src: &Path, dst: &Path, m: &Marker, kept: &[(String, serde_json::Value)], enabled: bool,
           carry: Option<Carry>, persist: impl FnOnce(&Placement) -> Result<()>) -> Result<(Option<String>, Vec<String>)> {
    copy_in_with(roots, src, dst, m, kept, enabled, carry, &[], None, false, persist)
}

/// The last step of publishing a staged copy (tests make it fail).
fn rename_in(staged: &Path, dst: &Path) -> Result<()> {
    #[cfg(test)]
    if tests::FAIL_RENAME_IN.with(|f| f.replace(false)) { return Err(Error::new(ErrorCode::Io, "placing: injected rename failure")); }
    crate::durable::rename_dir(staged, dst).map_err(|e| Error::new(e.code, format!("placing {}: {}", dst.display(), e.message)))
}

/// Shared placement transaction. Both generic player files (`carry`) and native game-folder settings (`settings`)
/// go over the staged Library copy only after its receipt is taken; neither becomes a disposable shipped default.
/// `game_folder`: a copy in `<game>/mods/` ([`Placement::game_folder`]), with its [`settings_key`]; player files set
/// aside go to the [`kept_dir`] of that key (one native package can have several such folders).
/// `sf_switch`: an EML copy in the mods folder ShroudForge reads while ShroudForge runs the profile's EML mods. It gets
/// ShroudForge's switch (`enabled`) as a ShroudForge mod's copy does, and `kept` carries the player's ShroudForge
/// settings to it the same way.
#[allow(clippy::too_many_arguments)]
fn copy_in_with(roots: Roots, src: &Path, dst: &Path, m: &Marker, kept: &[(String, serde_json::Value)], enabled: bool,
                carry: Option<Carry>, settings: &[(String, Vec<u8>)], game_folder: Option<&str>, sf_switch: bool,
                persist: impl FnOnce(&Placement) -> Result<()>) -> Result<(Option<String>, Vec<String>)> {
    refuse_symlink_path(roots.data, src)?;
    refuse_symlink_path(roots.game, dst)?;
    // A native settings companion is a subtree of its selected Library package; the marker still identifies that
    // package, not an invented executable mod. Verify the parent package and the copied subtree independently.
    let key = game_folder.unwrap_or(&m.id);
    let package = if m.kind == ModKind::Native && game_folder.is_some() {
        src.parent().filter(|p| p.file_name().is_some_and(|n| n.eq_ignore_ascii_case("mods"))).and_then(Path::parent)
            .ok_or_else(|| Error::invalid("native settings must be under the package's mods folder"))?
    } else { src };
    if crate::hash::dirhash(package)? != m.hash {
        return Err(crate::library::changed_error(&crate::library::LibraryRef { kind: m.kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() }, package));
    }
    let source_hash = crate::hash::dirhash(src)?;
    let parent = dst.parent().ok_or_else(|| Error::invalid("no mod parent"))?;
    crate::durable::ensure_dir(parent)?;
    // the staging folder is named durably before it is made: a stop from here on leaves nothing Kiln cannot find again
    // (sweep_staging). Declared before the folder, so its guard is dropped after it.
    let staging = StagingGuard::begin(roots.game, dst, m, game_folder.is_some())?;
    if crate::kept::stop_here(crate::kept::Step::StagingRecorded) { panic!("injected crash at StagingRecorded"); }
    let tmp = staging.create()?;
    if crate::kept::stop_here(crate::kept::Step::StagingMade) { std::mem::forget(tmp); panic!("injected crash at StagingMade"); }
    let staged = tmp.path().join("new");
    crate::library::copy_mod_tree(src, &staged)?;
    if crate::kept::stop_here(crate::kept::Step::StagingCopied) { std::mem::forget(tmp); panic!("injected crash at StagingCopied"); }
    if crate::hash::dirhash(&staged)? != source_hash || crate::hash::dirhash(package)? != m.hash {
        return Err(Error::new(ErrorCode::HashMismatch, "mod changed while placing"));
    }
    let mut warnings = Vec::new();
    // An EML package ShroudForge cannot read gets no switch: placed as before, it does not run under ShroudForge (the
    // caller's switch_on_eml_copy says why).
    let switched = (m.kind == ModKind::ShroudForge || (m.kind == ModKind::Eml && sf_switch)) && match crate::shroudforge::set_enabled(&staged, enabled) {
        Ok(_) => true,
        Err(_) if m.kind == ModKind::Eml => false,
        Err(e) => return Err(e),
    };
    let extension = if switched {
        // Record the Library defaults before carrying the player's settings to an upgraded copy. Carried changes
        // remain player-owned, so cleanup retains them even after a version change.
        let expected = std::fs::read_to_string(staged.join("extended.mod.json"))?;
        let new = crate::shroudforge::read_mod(&staged)?;
        for (key, value) in kept {
            let Some(default) = new.settings.iter().find(|s| &s.key == key).map(|s| s.value.clone()) else { continue };
            // a value this version refuses (another range, a whole number, a shortcut syntax) keeps its default: the
            // update and every other mod of the profile go on, and the player is told the old value
            match crate::shroudforge::set_setting(&staged, key, value) {
                Ok(_) => {}
                Err(e) if e.code == ErrorCode::InvalidArgument => warnings.push(format!(
                    "{}:{}: the setting {key} was {value}, which version {} does not accept ({}); it starts with that version's default {default}",
                    m.kind.as_str(), m.id, m.version, e.message)),
                Err(e) => return Err(e),
            }
        }
        Some(expected)
    } else if m.kind == ModKind::Eml {
        // an EML copy ShroudForge does not run now still ships its file: Kiln's bytes are its proof once ShroudForge
        // runs it (switch_eml_copy) and the player changes a value there
        std::fs::read_to_string(staged.join("extended.mod.json")).ok()
    } else { None };
    crate::util::write_json_atomic(&staged.join(MARKER), m)?;
    // The receipt lists the Library copy only: carried files and changed SF settings remain the player's.
    let receipt = Placement { path: dst.to_path_buf(), marker: m.clone(), files: placement_files(&staged, m.kind)?, extension,
        game_folder: game_folder.is_some() };
    let done = match &carry {
        Some(c) => Some(carry_in(roots.game, m.kind, key, c, &staged)?),
        None => None,
    };
    for (rel, bytes) in settings {
        crate::bundle::safe_rel_path(rel)?;
        // ShroudForge's switch and nothing more, kept from an earlier copy (a stash of 0.2.0-dev.28 holds the one made by
        // hand): the switch is Kiln's to write (above, or switch_eml_copy), never the player's setting
        if m.kind == ModKind::Eml && rel == "extended.mod.json" && std::str::from_utf8(bytes).is_ok_and(bare_eml_switch) { continue; }
        let to = staged.join(rel);
        refuse_symlink_path(&staged, &to)?;
        if let Some(p) = to.parent() { std::fs::create_dir_all(p).map_err(io_at(p, "creating"))?; }
        std::fs::write(&to, bytes).map_err(io_at(&to, "writing"))?;
    }
    crate::durable::flush_contents(&staged)?;
    crate::durable::flush_dir(tmp.path())?;
    let old = tmp.path().join("old");
    let replaced = dst.exists();
    // the intent first, durably: a stop from here on is finished or put back before the next placement looks at the
    // copies (recover_publications)
    let publication = Publication { path: dst.to_path_buf(), from: if replaced { marker(dst) } else { None },
        to: receipt.clone(), parked: replaced.then(|| old.clone()) };
    begin_publication(roots.game, publication.clone())?;
    if replaced && let Err(e) = crate::durable::rename_dir(dst, &old) {
        return Err(preserve_recovery(tmp, e));
    }
    if crate::kept::stop_here(crate::kept::Step::Parked) { std::mem::forget(tmp); panic!("injected crash at Parked"); }
    #[cfg(all(test, windows))]
    if replaced { placement_staging_tests::after_park(&old); }
    #[cfg(feature = "sfi-scan")]
    crate::sfi_activation::boundary(crate::sfi_activation::Boundary::PlacementParked);
    if let Err(e) = rename_in(&staged, dst) {
        // A rename can succeed before its flush fails. Preserve both trees and its journal in that case.
        if dst.exists() && !staged.exists() { return Err(preserve_recovery(tmp, e)); }
        if replaced {
            if let Err(e) = crate::durable::rename_dir(&old, dst) {
                return Err(preserve_recovery(tmp, e));
            }
        }
        return Err(e);
    }
    if crate::kept::stop_here(crate::kept::Step::Published) { std::mem::forget(tmp); panic!("injected crash at Published"); }
    #[cfg(feature = "sfi-scan")]
    crate::sfi_activation::boundary(crate::sfi_activation::Boundary::PlacementPublished);
    if let Err(error) = persist(&receipt) {
        if placements(roots.game).is_ok_and(|rs| rs.iter().any(|r| same_folder(&r.path, &receipt.path) && r.marker == receipt.marker && r.files == receipt.files)) {
            return Err(preserve_recovery(tmp, error));
        }
        if let Err(e) = crate::durable::rename_dir(dst, &staged) {
            return Err(preserve_recovery(tmp, e));
        }
        if replaced {
            if let Err(e) = crate::durable::rename_dir(&old, dst) {
                return Err(preserve_recovery(tmp, e));
            }
        }
        return Err(error);
    }
    if crate::kept::stop_here(crate::kept::Step::ReceiptSaved) { std::mem::forget(tmp); panic!("injected crash at ReceiptSaved"); }
    #[cfg(feature = "sfi-scan")]
    crate::sfi_activation::boundary(crate::sfi_activation::Boundary::PlacementReceipt);
    if replaced {
        // The journal owns the parked copy now. A recursive temporary-directory drop could lose its marker.
        tmp.keep();
        if let Err(e) = drop_parked(roots.game, &publication, roots.route) {
            warnings.push(staging_cleanup_note(&staging.folder, &e));
        }
    }
    let said = match (carry, done) {
        (Some(c), Some(done)) => carried(roots.game, m.kind, key, &c, &done, dst)?,
        _ => None,
    };
    Ok((said, warnings))
}

fn remove_copy(game: &Path, dst: &Path, persist: impl FnOnce() -> Result<()>) -> Result<()> {
    refuse_symlink_path(game, dst)?;
    let parent = dst.parent().ok_or_else(|| Error::invalid("no mod parent"))?;
    let tmp = crate::library::TempDir::new(parent, "kiln-remove")?;
    let parked = tmp.path().join("removed");
    std::fs::rename(dst, &parked).map_err(io_at(dst, "removing"))?;
    if let Err(error) = persist() {
        if let Err(e) = std::fs::rename(&parked, dst) {
            return Err(preserve_recovery(tmp, io_at(dst, "restoring removed mod")(e)));
        }
        return Err(error);
    }
    Ok(())
}

/// Keep the shared list unchanged on a failed write: the folder transaction will roll that copy back.
fn put_placement(game: &Path, receipts: &mut Vec<Placement>, receipt: &Placement) -> Result<()> {
    let mut next = receipts.iter().filter(|r| !same_folder(&r.path, &receipt.path)).cloned().collect::<Vec<_>>();
    next.push(receipt.clone());
    save_placements(game, &next)?;
    *receipts = next;
    Ok(())
}

/// Publish a removal's receipt only after the folder transaction succeeds. A later mod must never save the
/// rolled-back removal of an earlier mod from this run.
fn remove_placement(game: &Path, receipts: &mut Vec<Placement>, dst: &Path) -> Result<()> {
    let next = receipts.iter().filter(|r| !same_folder(&r.path, &dst)).cloned().collect::<Vec<_>>();
    if std::fs::symlink_metadata(dst).is_ok() {
        remove_copy(game, dst, || save_placements(game, &next))?;
    } else {
        save_placements(game, &next)?;
    }
    *receipts = next;
    Ok(())
}

/// A placed folder that cannot safely be removed. It stays at `path`; the foreign loader may still run it.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RetainedPlacement {
    pub path: PathBuf,
    pub reason: String,
    pub may_run: bool,
    /// The profile has this mod off (or no longer has it) while the folder stays: what may run from it is a mod the
    /// player switched off. The launcher shows this one even with its notes about mod folders switched off.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub off: bool,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlacementCleanup {
    pub removed: Vec<PathBuf>,
    pub retained: Vec<RetainedPlacement>,
    /// Files the mods wrote into removed copies, now in [`KEPT_MOD_FILES`]: one sentence per mod, as
    /// [`PlaceReport::kept_files`]. Absent or empty: none.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub kept_files: Vec<String>,
}

impl PlacementCleanup {
    pub fn warning(&self) -> Option<String> {
        (!self.retained.is_empty()).then(|| format!(
            "Kept mod folders to preserve player files: {}. These mods may still run through Kiln or another loader; review or move these folders with the game closed.",
            self.retained.iter().map(|r| format!("{} ({})", r.path.display(), r.reason)).collect::<Vec<_>>().join("; ")))
    }
}

/// A receipt is not permission to remove an arbitrary path, even when its marker and contents still match.
fn check_placement_path(game_dir: &Path, receipt: &Placement, route: &Route) -> Result<()> {
    let dst = &receipt.path;
    let root = match receipt.marker.kind {
        // (ShroudForge's mods folder on the game's route: <game>/mods under Kiln's interpreter)
        ModKind::ShroudForge => route.sf_mods(game_dir),
        ModKind::Set => game_dir.join(SET_MODS),
        ModKind::Emf => game_dir.join("emf/mods"),
        ModKind::Greeneye => game_dir.join(GREENEYE_MODS),
        ModKind::Dllmod => game_dir.join(crate::dllmod::RUN_FOLDER),
        ModKind::Eml if in_folder(dst, &route.sf_mods(game_dir)) => route.sf_mods(game_dir),
        ModKind::Eml | ModKind::Flame | ModKind::Shroudtopia => game_dir.join("mods"),
        ModKind::Native | ModKind::Xhl if receipt.game_folder => game_dir.join(EML_GAME_MODS),
        _ => PathBuf::new(),
    };
    if root.as_os_str().is_empty() || !in_folder(dst, &root) {
        return Err(Error::new(ErrorCode::Refused, "placement folder changed or is not an engine mod folder"));
    }
    Ok(())
}

/// Undo profile delivery, not the player's mod installation. Requires a trusted receipt AND matching contents;
/// markers alone never authorize deletion. Conflicts stay in place with structured, visible recovery instructions.
/// Archives and other loaders' working backups are deliberately not ours to restore to vanilla.
pub fn unplace(dirs: &DataDirs, game_dir: &Path) -> Result<PlacementCleanup> {
    let file = placements_file(game_dir);
    refuse_symlink_path(game_dir, &file)?;
    // No delivery receipt means no ownership to undo. Do not create state (including a lock) in an otherwise
    // untouched installation; adopted pre-existing runtime files must still roundtrip byte-for-byte.
    let staging = staging_file(game_dir);
    let receipted = file.try_exists().map_err(io_at(&file, "inspecting"))?;
    if !receipted && !staging.try_exists().map_err(io_at(&staging, "inspecting"))? { return Ok(PlacementCleanup::default()); }
    let _lock = engine_lock(game_dir, &game_dir.join("kiln/state"))?;
    let route = crate::sfi_routing::route_of(game_dir);
    let _scope = RouteScope::enter(&route);
    let mut receipts = placements(game_dir)?;
    let notes = recover_publications(game_dir, &mut receipts, &route)?;
    // a first placement stopped before its receipt: only what it staged to take out
    if !receipted { return Ok(PlacementCleanup { kept_files: notes, ..PlacementCleanup::default() }); }
    let mut report = PlacementCleanup { kept_files: notes, ..PlacementCleanup::default() };
    for receipt in receipts.clone() {
        let dst = &receipt.path;
        let kind = receipt.marker.kind;
        if is_xhl_core_copy(game_dir, &receipt) {
            match remove_xhl_core_copy(game_dir, &mut receipts, &receipt) {
                Ok(changed) if changed.is_empty() => report.removed.push(dst.clone()),
                Ok(changed) => report.retained.push(xhl_core_kept(dst, &changed)),
                Err(e) => report.retained.push(RetainedPlacement { path: dst.clone(), reason: reason_at(dst, e.message), may_run: false, off: false }),
            }
            continue;
        }
        let check = (|| -> Result<Vec<String>> {
            // (a copy left in the other route's folder after a route change is Kiln's to take out too)
            check_placement_path(game_dir, &receipt, &route)
                .or_else(|e| if other_route_folder(game_dir, &receipt, &route) { Ok(()) } else { Err(e) })?;
            refuse_symlink_path(game_dir, dst)?;
            if !dst.exists() { return Ok(Vec::new()); }
            let have = owned(game_dir, &receipts, dst, kind, &receipt.marker.id)?
                .ok_or_else(|| Error::new(ErrorCode::Refused, "placement ownership could not be verified"))?;
            // Greeneye and Flame: a copy its mod only added files to (settings, logs) goes, those files wait in kept_dir
            // as on a switch-off: left in greeneye/ or mods/ it would run without the profile (the plugins' drop-in
            // scan of the legacy layout, the engines' own loaders). An EMF Lua mod's copy, placed with or without
            // EMF's own loader, the same: left in emf/mods, kiln-emf's drop-in scan would run it. A changed file Kiln
            // placed still keeps the whole copy (owned refuses).
            if run_folder(kind).is_some() || (kind == ModKind::Emf && crate::library::is_emf_lua(dst)) { return Ok(have.player); }
            if !have.player.is_empty() {
                return Err(Error::new(ErrorCode::Refused, format!(
                    "player files or runtime settings were added or changed: {}", some_names(&have.player))));
            }
            if kind == ModKind::ShroudForge {
                let text = std::fs::read_to_string(dst.join("extended.mod.json"))?;
                if receipt.extension.as_deref() != Some(text.as_str()) {
                    return Err(Error::new(ErrorCode::Refused, "ShroudForge settings changed, or an older receipt cannot prove they are unchanged"));
                }
            }
            // an EML copy's ShroudForge switch is the profile's; its setting values may be the player's
            if kind == ModKind::Eml && sf_values_changed(dirs, dst, &receipt) {
                return Err(Error::new(ErrorCode::Refused, "its ShroudForge settings (extended.mod.json) were changed since Kiln placed it (values set in the game, or an edit)"));
            }
            Ok(Vec::new())
        })();
        let player = match check {
            Ok(player) => player,
            Err(e) => {
                // a ShroudForge copy keeps its XHL-Core ini set aside, as it was while the mod was off: the result says so
                let parked = if kind == ModKind::ShroudForge { parked_ini_note(dst) } else { String::new() };
                report.retained.push(RetainedPlacement { path: dst.clone(), reason: format!("{}{parked}", reason_at(dst, e.message)), may_run: true, off: true });
                continue;
            }
        };
        let said = if player.is_empty() { None } else {
            match keep_player_files(game_dir, dst, kind, &receipt.marker.id, &player) {
                Ok(said) => said,
                Err(e) => {
                    report.retained.push(RetainedPlacement { path: dst.clone(), reason: reason_at(dst, e.message), may_run: true, off: true });
                    continue;
                }
            }
        };
        if dst.exists() {
            remove_copy(game_dir, dst, || {
                receipts.retain(|r| !same_folder(&r.path, &dst));
                save_placements(game_dir, &receipts)
            })?;
            report.removed.push(dst.clone());
            report.kept_files.extend(said);
        } else {
            receipts.retain(|r| !same_folder(&r.path, &dst));
            save_placements(game_dir, &receipts)?;
        }
    }
    #[cfg(feature = "sfi-scan")]
    if !receipts.iter().any(|r| r.marker.kind == ModKind::ShroudForge) {
        record_interpreter_route(game_dir, false)?;
    }
    Ok(report)
}

/// Only a profile's own switch advances the exact cleanup receipt. If the player changed anything else, keep the
/// earlier expected bytes, so subsequent activation cannot accidentally adopt those edits as disposable.
fn switch_copy(game: &Path, receipts: &mut [Placement], dst: &Path, enabled: bool) -> Result<()> {
    refuse_symlink_path(game, &dst.join("extended.mod.json.tmp"))?;
    let current = std::fs::read_to_string(dst.join("extended.mod.json"))?;
    let index = receipts.iter().position(|r| same_folder(&r.path, &dst));
    let unchanged = index.is_some_and(|i| receipts[i].extension.as_deref() == Some(current.as_str()));
    crate::shroudforge::set_enabled(dst, enabled)?;
    if unchanged {
        let mut next = receipts.to_vec();
        let saved = (|| {
            next[index.expect("checked")].extension = Some(std::fs::read_to_string(dst.join("extended.mod.json"))?);
            save_placements(game, &next)
        })();
        if let Err(e) = saved {
            if let Err(back) = crate::util::write_atomic_exclusive(&dst.join("extended.mod.json"), current.as_bytes()) {
                return Err(Error::new(e.code, format!("{}; the previous ShroudForge switch could not be restored: {}", e.message, back.message)));
            }
            return Err(e);
        }
        receipts.clone_from_slice(&next);
    }
    Ok(())
}

// ---- a player's own folder handed to Kiln ----

/// A player's own ShroudForge folder that serves a profile entry ([`PlaceReport::own`]), and whether Kiln can take it
/// over ([`adopt`]). Kiln never does that by itself.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct OwnFolder {
    pub kind: ModKind,
    pub id: String,
    pub version: String,
    /// The player's folder in the game.
    pub path: PathBuf,
    /// The folder Kiln's copies of this mod have, `<mods>/<id>`, when the player's is called something else: taking it
    /// over renames it (ShroudForge finds a package by the id in its mod.json, not by its folder's name).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub rename_to: Option<PathBuf>,
    /// None: its files are the Library entry's, and Kiln can take it over. Else why not, in a sentence that names the
    /// first file that differs.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub refusal: Option<String>,
}

/// What [`adopt`] did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Adopted {
    pub kind: ModKind,
    pub id: String,
    pub version: String,
    /// The folder, Kiln's placement now.
    pub path: PathBuf,
    /// The folder's path before, when it was renamed to `path`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub renamed_from: Option<PathBuf>,
    /// The folder was Kiln's already: nothing was changed.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub already: bool,
    /// The settings whose values differ from the mod's own: they are the player's and stay as they are.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub settings_kept: Vec<String>,
}

/// What serves a ShroudForge profile entry in the game, as far as [`adopt`] cares.
enum Own {
    /// Nothing of the player's: no folder is there (or only Kiln's copy would be).
    Nothing,
    /// The entry's folder is Kiln's placement already.
    Kilns(PathBuf),
    Folder(OwnPlan),
}

/// A player's folder and what taking it over takes.
struct OwnPlan {
    /// The player's folder, and Kiln's name for it (the same, or the folder is renamed).
    own: PathBuf,
    dst: PathBuf,
    src: PathBuf,
    want: Marker,
    /// The Library entry's inventory ([`placement_files`]): the receipt's.
    listed: std::collections::BTreeMap<String, String>,
    /// Why Kiln does not take it over; None: its files are the Library entry's.
    refusal: Option<String>,
    /// Settings whose values are the player's.
    kept: Vec<String>,
}

/// The sentence a refused folder gets: what differs, then the rule.
fn not_the_mods(m: &crate::profile::ProfileMod, what: impl std::fmt::Display) -> String {
    format!("Kiln cannot take this folder over: {what}. It takes a folder over only when every file in it is the file of \
        {} {} in your Library (the values of your settings may differ).", m.id, m.version)
}

/// extended.mod.json without what is the player's to change: the switch and each setting's value (a setting written
/// as its bare value keeps the kind of that value). Everything else in it is the mod's.
fn sf_extension_shape(mut doc: serde_json::Value) -> serde_json::Value {
    use serde_json::Value as V;
    let Some(obj) = doc.as_object_mut() else { return doc };
    obj.remove("enabled");
    if let Some(settings) = obj.get_mut("settings").and_then(V::as_object_mut) {
        for v in settings.values_mut() {
            match v.as_object_mut().filter(|o| o.contains_key("value")) {
                Some(o) => { o.remove("value"); }
                None => *v = V::String(match v { V::Null => "null", V::Bool(_) => "bool", V::Number(_) => "number", V::String(_) => "string",
                    V::Array(_) => "list", V::Object(_) => "object" }.into()),
            }
        }
    }
    doc
}

/// Compares a player's folder with the Library entry it would be a copy of: -> (the entry's inventory, why the folder
/// is not that entry, the settings whose values differ). Byte for byte, with two exceptions that are the player's:
/// the switch and the setting values in extended.mod.json (and the `targets` ShroudForge's own menu adds with its
/// default, [`extension_hash_untargeted`]). The marker file does not count.
#[allow(clippy::type_complexity)]
fn own_differs(game_dir: &Path, src: &Path, own: &Path, m: &crate::profile::ProfileMod)
               -> Result<(std::collections::BTreeMap<String, String>, Option<String>, Vec<String>)> {
    const EXT: &str = "extended.mod.json";
    let kind = ModKind::ShroudForge;
    let listed = placement_files(src, kind)?;
    let refused = |what: String| Ok((listed.clone(), Some(not_the_mods(m, what)), Vec::new()));
    if let Err(e) = refuse_symlink_path(game_dir, own) { return refused(format!("{} (a link is never Kiln's to manage)", e.message)); }
    if !std::fs::symlink_metadata(own).is_ok_and(|x| x.is_dir()) { return refused(format!("{} is not a folder", own.display())); }
    // what is in the folder: a link, a special file or a settings file that is no JSON stops here, named
    let now = match placement_files(own, kind) {
        Ok(now) => now,
        Err(e) if matches!(e.code, ErrorCode::Refused | ErrorCode::InvalidArgument | ErrorCode::Parse) => return refused(reason_at(own, e.message)),
        Err(e) => return Err(e),
    };
    let names: std::collections::BTreeSet<&String> = listed.keys().chain(now.keys()).collect();
    for rel in names {
        let what = match (listed.get(rel), now.get(rel)) {
            (Some(a), Some(b)) if a == b => continue,
            (Some(a), Some(_)) if rel == EXT && extension_hash_untargeted(own, &own.join(EXT), kind).as_ref() == Some(a) => continue,
            (Some(_), Some(_)) if rel == EXT => format!("{rel} differs from the mod's in more than its switch and your setting values"),
            (Some(_), Some(_)) => format!("{rel} is not the mod's file (its content differs)"),
            (Some(_), None) if rel.ends_with('/') => format!("the mod's folder {} is missing", rel.trim_end_matches('/')),
            (Some(_), None) => format!("the mod's file {rel} is missing"),
            (None, _) if rel.ends_with('/') => format!("the folder {} is not part of the mod", rel.trim_end_matches('/')),
            (None, _) => format!("{rel} is not one of the mod's files"),
        };
        return refused(what);
    }
    // The inventory leaves the whole `settings` object out of that file's hash (values are the player's). Here the
    // rest of each setting has to be the mod's too: a description, range or list of choices edited by hand would be
    // replaced at the mod's next update without a word.
    let (Some(theirs), Some(mut mine)) = (read_json_checked(library_root(src), &src.join(EXT))?, read_json_checked(game_dir, &own.join(EXT))?) else {
        return refused(format!("{EXT} cannot be read"));
    };
    if theirs.get("targets").is_none() && extension_hash_untargeted(own, &own.join(EXT), kind).is_some()
        && let Some(o) = mine.as_object_mut() {
        o.remove("targets");
    }
    if sf_extension_shape(theirs) != sf_extension_shape(mine) {
        return refused(format!("{EXT} differs from the mod's in more than its switch and your setting values (a setting's description, range or choices, or a setting that is not the mod's)"));
    }
    // ShroudForge has to be able to read it, or Kiln could never switch it
    let (lib, sf) = match (crate::shroudforge::read_mod(src), crate::shroudforge::read_mod(own)) {
        (Ok(lib), Ok(sf)) => (lib, sf),
        (Err(e), _) | (_, Err(e)) => return refused(format!("ShroudForge cannot read the package ({})", e.message)),
    };
    let kept = sf.settings.iter().filter(|s| lib.settings.iter().find(|l| l.key == s.key).is_some_and(|l| l.value != s.value))
        .map(|s| s.key.clone()).collect();
    Ok((listed, None, kept))
}

/// What serves the ShroudForge entry `m` in `game_dir` and what [`adopt`] would do with it. Errors are the hard
/// refusals placing has too (a link on the way to the Library entry or the mods folder, a Library entry that changed
/// on disk, a copy of Kiln's own whose files changed); what is wrong with a player's folder is its `refusal`.
fn own_plan(dirs: &DataDirs, game_dir: &Path, receipts: &[Placement], m: &crate::profile::ProfileMod, route: &Route) -> Result<Own> {
    let kind = ModKind::ShroudForge;
    // path_of validates id, version and hash before any destination is joined or touched.
    let src = crate::library::path_of(dirs, &crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() })?;
    refuse_symlink_path(&dirs.root, &src)?;
    let root = route.sf_mods(game_dir);
    refuse_symlink_path(game_dir, &root)?;
    let dst = root.join(&m.id);
    if owned(game_dir, receipts, &dst, kind, &m.id)?.is_some() { return Ok(Own::Kilns(dst)); }
    // the folders that hold this package, by the id ShroudForge knows it by
    let package = sf_package_id(&src);
    let mut holders: Vec<PathBuf> = std::fs::read_dir(&root).into_iter().flatten().flatten().map(|e| e.path())
        .filter(|p| p.is_dir() && package.is_some() && sf_package_id(p) == package).collect();
    holders.sort();
    // (one folder under two spellings where names ignore case, as on Windows, is one folder)
    let same = |a: &Path, b: &Path| a == b || std::fs::canonicalize(a).is_ok_and(|a| std::fs::canonicalize(b).is_ok_and(|b| a == b));
    let there = std::fs::symlink_metadata(&dst).is_ok();
    let dst_holds = holders.iter().any(|p| same(p, &dst));
    let want = Marker { format: 1, kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    let refused = |own: PathBuf, refusal: String| Ok(Own::Folder(OwnPlan { own, dst: dst.clone(), src: src.clone(), want: want.clone(),
        listed: Default::default(), refusal: Some(refusal), kept: Vec::new() }));
    if holders.len() > 1 {
        let all: Vec<String> = holders.iter().map(|p| p.display().to_string()).collect();
        return refused(if dst_holds { dst.clone() } else { holders[0].clone() }, format!("Kiln cannot take this folder over: more than one of your folders \
            holds this mod's package ({}). ShroudForge leaves out a package it finds twice: keep one of them first.", all.join(", ")));
    }
    let own = match (there, holders.first()) {
        (false, None) => return Ok(Own::Nothing),
        // the folder with the name Kiln's copies have: it holds the package, or nothing else does (then its files say what it is)
        (true, None) => dst.clone(),
        (true, Some(_)) if dst_holds => dst.clone(),
        // the package is in a folder of another name, and the name Kiln's copies have is taken by something else
        (true, Some(holder)) => return refused(holder.clone(), format!("Kiln cannot take this folder over: Kiln's copies of this mod are called {}, and \
            another folder of yours has that name ({}) and holds something else. Rename or move that folder first.", m.id, dst.display())),
        (false, Some(holder)) => holder.clone(),
    };
    if crate::hash::dirhash(&src)? != m.hash {
        return Err(crate::library::changed_error(&crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() }, &src));
    }
    let (listed, refusal, kept) = own_differs(game_dir, &src, &own, m)?;
    Ok(Own::Folder(OwnPlan { own, dst, src, want, listed, refusal, kept }))
}

/// The player's own ShroudForge folders that serve entries of `profile` in `game_dir`, each with whether Kiln can take
/// it over ([`adopt`]). Reads only: nothing is written, no lock file is made. An entry Kiln cannot look at (its Library
/// entry is gone, a link is in the way) is left out; [`place`] reports those.
pub fn own_folders(dirs: &DataDirs, profile: &crate::profile::Profile, game_dir: &Path) -> Result<Vec<OwnFolder>> {
    let receipts = placements(game_dir)?;
    let route = crate::sfi_routing::route_of(game_dir);
    let mut out = Vec::new();
    for m in profile.mods.list(ModKind::ShroudForge) {
        if let Ok(Own::Folder(p)) = own_plan(dirs, game_dir, &receipts, m, &route) {
            out.push(OwnFolder { kind: ModKind::ShroudForge, id: m.id.clone(), version: m.version.clone(), rename_to: (p.own != p.dst).then(|| p.dst.clone()),
                path: p.own, refusal: p.refusal });
        }
    }
    Ok(out)
}

/// "Let Kiln manage this folder": makes the player's own ShroudForge folder that serves the profile entry `id` Kiln's
/// placement, as if [`place`] had copied it there. Only on the player's explicit request, and only when its files are
/// byte for byte the Library entry's ([`own_differs`]; a difference in the switch and in the player's setting values is
/// fine and stays): anything else is refused (`Refused`) with the first file that differs.
///
/// Nothing in the folder is rewritten. It gets the marker file, the name Kiln's copies have (`<mods>/<id>`) when it had
/// another, and a receipt that lists the Library entry's files, so the setting values in it stay the player's as in any
/// placed copy. From then on activation switches it, updates it to the profile's version (carrying the values) and
/// removes it with the mod, as [`place`] and [`unplace`] do for a copy Kiln placed. A folder that is Kiln's already is
/// left as it is (`already`).
///
/// Order: the name, the marker, then the receipt, and only the receipt makes the folder Kiln's ([`owned`]). A stop
/// before the receipt leaves a folder with a marker and no receipt, which Kiln reads as the player's own (markers never
/// grant ownership), and this can run again. A receipt that cannot be written takes the marker and the name back.
pub fn adopt(dirs: &DataDirs, profile: &crate::profile::Profile, game_dir: &Path, kind: ModKind, id: &str) -> Result<Adopted> {
    if kind != ModKind::ShroudForge {
        return Err(Error::new(ErrorCode::Unsupported, format!("Kiln takes over ShroudForge folders only, not {} folders", kind.label())));
    }
    let m = profile.mods.list(kind).iter().find(|m| m.id == id)
        .ok_or_else(|| Error::not_found(format!("{} mod {id} is not in profile {}", kind.as_str(), profile.id)))?;
    let _lock = engine_lock(game_dir, &game_dir.join("kiln/state"))?;
    let route = crate::sfi_routing::route_of(game_dir);
    let _scope = RouteScope::enter(&route);
    let mut receipts = placements(game_dir)?;
    let done = |path: PathBuf, renamed_from: Option<PathBuf>, already: bool, settings_kept: Vec<String>|
        Adopted { kind, id: m.id.clone(), version: m.version.clone(), path, renamed_from, already, settings_kept };
    let plan = match own_plan(dirs, game_dir, &receipts, m, &route)? {
        Own::Kilns(path) => return Ok(done(path, None, true, Vec::new())),
        Own::Nothing => return Err(Error::not_found(format!("no folder of yours holds {}:{id} in {}: there is nothing to take over",
            kind.as_str(), route.sf_mods(game_dir).display()))),
        Own::Folder(plan) => plan,
    };
    if let Some(why) = plan.refusal {
        return Err(Error::new(ErrorCode::Refused, format!("{}: {why}", plan.own.display())));
    }
    // The file a copy Kiln places from this version holds for the folder's switch: what cleanup compares with
    // ([`unplace`]). A folder with values of the player's differs from it, and is kept then as a placed copy would be.
    let switch = crate::shroudforge::read_mod(&plan.own)?.enabled;
    let extension = crate::shroudforge::extension_with_switch(&plan.src, switch)?;
    let (own, dst) = (&plan.own, &plan.dst);
    let renamed = own != dst;
    refuse_symlink_path(game_dir, &dst.join(MARKER))?;
    if renamed { adopt_step(AdoptStep::Rename, || std::fs::rename(own, dst).map_err(io_at(own, "renaming")))?; }
    let marker_file = dst.join(MARKER);
    let before = std::fs::read(&marker_file).ok();
    // takes back what was done to the folder: the marker as it was (or none), then the name
    let undo = |error: Error| -> Error {
        let marker = match &before {
            Some(bytes) => crate::util::write_atomic(&marker_file, bytes),
            None => match std::fs::remove_file(&marker_file) {
                Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(io_at(&marker_file, "removing")(e)),
                _ => Ok(()),
            },
        };
        let name = if renamed { std::fs::rename(dst, own).map_err(io_at(dst, "renaming back")) } else { Ok(()) };
        match marker.and(name) {
            Ok(()) => error,
            // still the player's folder (no receipt names it); say what is left in it
            Err(left) => Error::new(error.code, format!("{}; the folder could not be put back as it was ({}): it is still your own, at {}",
                error.message, left.message, if dst.exists() { dst.display() } else { own.display() })),
        }
    };
    // What an earlier try's failed marker write left is Kiln's, not the player's: it goes. The marker is written through a
    // temporary file of a name no file there has, removed when the write fails, so a failure leaves nothing to block the
    // next try.
    for e in std::fs::read_dir(dst).map_err(io_at(dst, "reading"))?.flatten() {
        if e.file_name().to_str().is_some_and(marker_temp) && e.file_type().is_ok_and(|t| t.is_file() || t.is_symlink()) {
            let _ = std::fs::remove_file(e.path());
        }
    }
    let marker_json = serde_json::to_string_pretty(&plan.want).map(|t| t + "\n").map_err(|e| Error::new(ErrorCode::Internal, e.to_string()))?;
    if let Err(e) = adopt_step(AdoptStep::Marker, || crate::util::write_atomic_exclusive(&marker_file, marker_json.as_bytes())) { return Err(undo(e)); }
    // The receipt lists the Library copy only: the switch and the setting values in the folder remain the player's.
    let receipt = Placement { path: dst.clone(), marker: plan.want.clone(), files: plan.listed.clone(), extension: Some(extension), game_folder: false };
    if let Err(e) = adopt_step(AdoptStep::Receipt, || put_placement(game_dir, &mut receipts, &receipt)) { return Err(undo(e)); }
    // Kiln's from now on: the files the receipt lists are writable like a copy Kiln places (a read-only one kept
    // the player's settings from being saved)
    writable_placed_files(game_dir, std::slice::from_ref(&receipt));
    Ok(done(dst.clone(), renamed.then(|| own.clone()), false, plan.kept))
}

/// The steps of [`adopt`] that change something, in order. A test stops before one as a crash would: it unwinds from
/// there, and nothing is taken back.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum AdoptStep { Rename, Marker, Receipt }

fn adopt_step<T>(step: AdoptStep, run: impl FnOnce() -> Result<T>) -> Result<T> {
    #[cfg(test)]
    if tests::STOP_ADOPT_BEFORE.with(|s| s.get()) == Some(step) { panic!("adopt stopped before {step:?}"); }
    let _ = step;
    run()
}

/// The `id` a mod's own manifest names (`mod.json`, for EML, EMF, Greeneye, Flame and Shroudtopia 1.0), as written.
pub(crate) fn manifest_id_raw(dir: &Path) -> Option<String> {
    let file = dir.join("mod.json");
    if std::fs::metadata(&file).ok()?.len() > 1024 * 1024 { return None; }
    read_json(&file)?.get("id")?.as_str().map(str::to_owned)
}

/// A folder in `root` other than `dst` that holds the same mod (the same manifest id, case ignored) and is not one of
/// Kiln's copies of this kind: the player installed it there. Real EML stops the game on a duplicate id, so Kiln places
/// no second copy beside it, whatever its folder is called; Copy mode names it only under the core's folder name rule
/// (profile::render falls back to the copy under kiln/profiles/).
pub(crate) fn same_mod_elsewhere(root: &Path, kind: ModKind, src: &Path, dst: &Path) -> Option<PathBuf> {
    let id = manifest_id_raw(src)?;
    std::fs::read_dir(root).ok()?.flatten().map(|e| e.path())
        .filter(|p| p != dst && p.is_dir() && !marker(p).is_some_and(|m| m.kind == kind))
        .find(|p| manifest_id_raw(p).is_some_and(|other| other.eq_ignore_ascii_case(&id)))
}

/// Reconcile only copies authorized by the install's receipt. Markers shipped in archives do not grant ownership.
///
/// ShroudForge and SET: always (their plugins read only their own folder). Greeneye and Flame: always, in their
/// [`run_folder`] (their mods read and write their own files there). EML, EMF and Shroudtopia
/// (own_loaders::PLACED_FOR_LOADER): only while that engine's own loader is installed ([`crate::own_loaders::find`]),
/// because that loader reads only its own folder and never the Library. Then the profile's enabled mods are copied
/// there as `<folder>/<library id>/` with the marker, current copies are kept, Kiln's copies of mods switched off or
/// gone from the profile are removed. Without that loader Kiln's copies of the kind are removed again (the plugin runs
/// the mods from the Library and skips marked copies). EMF's Lua mods are the exception: EMF's lua mod reads their files
/// only in emf/mods, so they are copied there with or without EMF's own loader ([`EMF_MODS`]). Player folders are never
/// touched.
///
/// When that loader is ShroudForge (Kiln hosts it, or its own loader is installed), Kiln's EML copies in its mods folder
/// (the game-folder ones too) carry ShroudForge's switch: ShroudForge runs a package there only while its
/// `extended.mod.json` says `enabled: true`. A copy without that file gets the one ShroudForge's own Modloader writes for
/// a legacy EML package, a shipped one only its `enabled` value (byte-preserving). The file is part of what Kiln placed;
/// the setting values in it are the player's afterwards, carried to the next version as a ShroudForge mod's are, and a
/// copy holding them is kept (switched off) rather than removed. The profile is the switch, as for ShroudForge mods.
pub fn place(dirs: &DataDirs, profile: &crate::profile::Profile, game_dir: &Path) -> Result<PlaceReport> {
    place_routed(dirs, profile, game_dir, &crate::sfi_routing::route_of(game_dir))
}

/// [`place`] on the route of the game's ShroudForge-format mods, decided once by the caller ([`crate::sfi_routing`]):
/// under Kiln's interpreter ShroudForge's mods folder is `<game>/mods`, Kiln's interpreter carries the EML mods where
/// Kiln's hosted ShroudForge did, and nothing below `<game>/shroudforge` is read or written.
pub fn place_routed(dirs: &DataDirs, profile: &crate::profile::Profile, game_dir: &Path, route: &Route) -> Result<PlaceReport> {
    let _scope = RouteScope::enter(route);
    let view = crate::own_loaders::ProfileView::of_profile(profile).with_library(dirs, profile);
    let loaders = crate::own_loaders::find_routed(game_dir, Some(&view), route);
    crate::own_loaders::check_runtime_eml_loader(&loaders, &view.eml_runtime)?;
    let mut rep = place_with(dirs, profile, game_dir, &loaders, route)?;
    rep.own_loaders = crate::own_loaders::notes(game_dir, &loaders, Some(&view));
    Ok(rep)
}

/// A copy activation leaves as it is: named in [`PlaceReport::changed`] and, with its path and the reason, in
/// [`PlaceReport::retained`]. Its own loader may still run it; the other mods of the profile go on.
fn retain(rep: &mut PlaceReport, tag: String, path: &Path, reason: impl Into<String>) {
    retain_off(rep, tag, path, reason, false);
}

/// [`retain`]; `off`: the profile has the mod off ([`RetainedPlacement::off`]).
fn retain_off(rep: &mut PlaceReport, tag: String, path: &Path, reason: impl Into<String>, off: bool) {
    rep.changed.push(tag);
    rep.retained.push(RetainedPlacement { path: path.to_path_buf(), reason: reason_at(path, reason.into()), may_run: true, off });
}

/// A profile entry the player's own folder serves (`own`): Kiln leaves the folder alone and places nothing. Said once
/// per activation in plain words ([`PlaceReport::own_notes`]); it is the player's installation, not a problem. `kind`:
/// a ShroudForge folder of a mod that is off says what hosted ShroudForge does with it ([`own_off_in_shroudforge`]).
fn own_folder(rep: &mut PlaceReport, tag: String, path: &Path, on: bool, kind: ModKind) {
    if on {
        rep.own_notes.push(format!("{tag}: the game uses your own folder {} for this mod; Kiln leaves it as it is and places no copy of its own.", path.display()));
    } else if kind == ModKind::ShroudForge {
        return own_off_in_shroudforge(rep, tag, path, true);
    } else {
        // off in the profile, but its loader may still run it from there: a safety note
        let note = format!("{tag}: your own folder {} stays as it is; Kiln never switches a folder it did not place.", path.display());
        rep.safety_notes.push(note.clone());
        rep.own_notes.push(note);
    }
    rep.own.push(tag);
}

/// The player's own folder `path` in ShroudForge's mods folder serves the entry `tag`, which the profile has off, and
/// ShroudForge may run it there (its own switch, which Kiln never writes). While Kiln hosts ShroudForge, kiln-shroudforge
/// (ShroudForge entries) and kiln-eml (EML entries) name it to the runtime at each start (0.2.0-dev.31.12, the fork's
/// optional export shroudforge_host_skip_packages), which skips it when it has that export; kiln.log says which. A
/// runtime without the export (an installed ShroudForge, a bundled one before the pin that has it) and ShroudForge's
/// own loader still run it, so the note promises the skip only for a runtime that takes the list. A safety note, in plain words. `adopt`: "Let Kiln
/// manage this folder" is offered for it (ShroudForge folders only, [`adopt`]).
fn own_off_in_shroudforge(rep: &mut PlaceReport, tag: String, path: &Path, adopt: bool) {
    let note = format!("{tag}: it is off in the profile, and your own folder {} stays as it is (Kiln never writes into a folder it did not \
        place). While Kiln hosts ShroudForge, Kiln has its runtime skip this folder at each start when that runtime takes Kiln's skip list \
        (Kiln's bundled runtime does from 0.2.0-dev.31.12 on); kiln.log says at each start whether it was skipped. Another runtime (your \
        installed ShroudForge, \"Use my installed ShroudForge\") or ShroudForge's own loader still runs it while its own ShroudForge switch \
        is on: to stop that, switch it off in Kiln's in-game menu (Mods > ShroudForge) or in ShroudForge's Modloader, {}or move the folder \
        out of the mods folder.",
        path.display(), if adopt { "choose \"Let Kiln manage this folder\" in Notes, " } else { "" });
    rep.safety_notes.push(note.clone());
    rep.own_notes.push(note);
    rep.own.push(tag);
}

/// [`own_folder`] for an EML entry the player's own folder serves. `sf`: the folder is the one ShroudForge reads while it
/// runs the EML mods, and ShroudForge runs a package there only while its switch is on, for this side. Kiln never writes
/// into the player's folder, so when ShroudForge does not run it the note says why, and where to switch it on when a
/// switch helps.
fn own_eml_folder(rep: &mut PlaceReport, tag: String, path: &Path, sf: bool, server: bool) {
    use crate::shroudforge::SfOff;
    let Some(off) = sf.then(|| crate::shroudforge::switched_off(path, server)).flatten() else { return own_folder(rep, tag, path, true, ModKind::Eml) };
    let folder = path.display();
    rep.own_notes.push(match off {
        // the words promised on Nexus (shroudforge::HAND_EML_OFF), then the folder; Kiln never writes into it
        SfOff::Switch(_) => format!("{tag}: {} Your folder: {folder}", crate::shroudforge::hand_eml_off(server, true)),
        SfOff::Side(why) => format!("{tag}: your own folder {folder} is in ShroudForge's mods folder, and {why}: ShroudForge runs it on \
            that side, not {}. Kiln leaves it as it is.", if server { "on this server" } else { "in this game" }),
        SfOff::Unreadable(why) => format!("{tag}: your own folder {folder} is in ShroudForge's mods folder, but ShroudForge cannot read it \
            ({why}), so it does not run while ShroudForge runs the EML mods, and no switch changes that. Kiln never writes into your own folder."),
    });
    rep.own.push(tag);
}

/// The ShroudForge setting values of the copy in `dst` ([`crate::shroudforge::read_mod`]), to carry to its next version:
/// none when it has no settings or ShroudForge cannot read it.
fn sf_settings(dst: &Path) -> Vec<(String, serde_json::Value)> {
    crate::shroudforge::read_mod(dst).map(|m| m.settings.into_iter().map(|s| (s.key, s.value)).collect()).unwrap_or_default()
}

/// [`retain`], with what still runs from that copy ([`still_runs`]) after the reason. A copy kept while its mod is off
/// that is an XHL-Core plugin folder names XHL-Core ([`XHL_LOADS`]): "its own loader" is not plain enough there.
fn retain_runs(rep: &mut PlaceReport, tag: String, path: &Path, reason: impl Into<String>, runs: String) {
    let reason = reason_at(path, reason.into());
    let off = runs.starts_with(OFF_IN_PROFILE);
    let xhl = if off && has_xhl_plugin_ini(path) { format!(" {XHL_LOADS}.") } else { String::new() };
    retain_off(rep, tag, path, format!("{}. {runs}{xhl}", reason.trim_end_matches('.')), off);
}

/// What XHL-Core does with a folder in the game's mods folder, for the sentences about a folder that may still run.
/// XHL-Core reads no profile and no ShroudForge switch.
const XHL_LOADS: &str = "XHL-Core loads every plugin folder in mods that has a native-plugin.ini, whatever the profile says";

/// The player's own folder `path` serves the entry `tag`, which the profile has off, and it is an XHL-Core plugin folder
/// while the game has XHL-Core: Kiln never removes a folder it did not place, so the mod still runs from there. A safety
/// note ([`PlaceReport::safety_notes`]), in plain words.
fn own_xhl_folder_off(rep: &mut PlaceReport, tag: String, path: &Path) {
    let note = format!("{tag}: it is off in the profile, but your own folder {} is still in the game's mods folder, and {XHL_LOADS}, so \
        the mod still runs. Kiln never removes a folder it did not place: to stop the mod, close the game and move that folder out of the \
        mods folder.", path.display());
    rep.safety_notes.push(note.clone());
    rep.own_notes.push(note);
    rep.own.push(tag);
}

/// XHL-Core's ini in Kiln's ShroudForge copy `dst` follows the profile's switch, as ShroudForge's switch in the copy does
/// ([`switch_copy`]). A ShroudForge mod that is an XHL-Core plugin too (Building Tools for ShroudForge: its DLL with
/// XHL-Core's native-plugin.ini) stays in the mods folder while it is off, as every ShroudForge copy does, and XHL-Core
/// reads no profile and no ShroudForge switch: it loaded the DLL from there without its ShroudForge side (inbox 86:
/// every start of the profile without it crashed while the mods loaded). So while the mod is off the ini is set aside
/// ([`park_plugin_ini`]) and XHL-Core skips the folder; switched on, it goes back as it was ([`unpark_plugin_ini`]).
/// Whether or not the game has XHL-Core now (`xhl`, asked once per placement, and only here for what is said: a rename
/// that fails is a folder that may still run where it has, a plain note where Kiln finds none): it may be installed
/// later, or run for one start only, and nothing else reads that ini while the mod is off (ShroudForge's DLL manager
/// loads no DLL of a mod it does not run). Only a copy Kiln placed, unchanged ([`owned`]), gets here.
/// `on`: the profile has the mod on; `gone`: it is not in the profile at all (for what is said). On, the ini is back
/// under its own name only while ShroudForge runs the copy (its switch on, the file as ShroudForge reads it): call it
/// after the switch is set. A copy ShroudForge does not run (an earlier version that stays switched off, a switch that
/// could not be set, settings it cannot read) keeps it aside, or XHL-Core would load the DLL alone, as in inbox 86.
fn sf_plugin_ini(rep: &mut PlaceReport, xhl: &mut Option<bool>, game: &Path, dst: &Path, tag: &str, on: bool, gone: bool) {
    let mut xhl_core = || *xhl.get_or_insert_with(|| xhl_host(game).available);
    if on && crate::shroudforge::read_mod(dst).is_ok_and(|sf| sf.enabled && sf.repair.is_empty()) {
        if let Err(e) = unpark_plugin_ini(game, dst) {
            rep.warnings.push(format!("{tag}: Kiln could not rename its native-plugin.ini{PARKED_INI_SUFFIX} in {} back to native-plugin.ini \
                ({}), so XHL-Core and ShroudForge do not load its DLL. Close the game and rename that file by hand.",
                dst.display(), reason_at(dst, e.message)));
        }
        return;
    }
    let (why, starts, back) = match (on, gone) {
        (true, _) => ("ShroudForge does not run this copy (its switch is off, or ShroudForge cannot read it)", "ShroudForge does not run this copy",
            "ShroudForge runs it again"),
        (false, true) => ("it is not in the profile", "It is not in the profile", "you switch the mod on"),
        (false, false) => ("it is off in the profile", OFF_IN_PROFILE, "you switch the mod on"),
    };
    match park_plugin_ini(game, dst) {
        Ok(Some((ini, parked))) if xhl_core() => rep.warnings.push(format!("{tag}: {why}, so Kiln renamed its {ini} in {} to {parked}, \
            and XHL-Core does not load it. Kiln renames it back when {back}.", dst.display())),
        Ok(_) => {}
        // XHL-Core not found: it may be there all the same (a start of another profile, a Wine drive Kiln cannot map, a
        // build of it Kiln does not know), so a plain note rather than a folder that may run
        Err(e) if !xhl_core() => rep.warnings.push(format!("{tag}: {why}, but Kiln could not rename its native-plugin.ini in {} ({}). If the \
            game has XHL-Core, it may still load the mod from there.", dst.display(), reason_at(dst, e.message))),
        Err(e) => rep.retained.push(RetainedPlacement { path: dst.to_path_buf(), may_run: true, off: !on, reason: format!(
            "{}, but Kiln could not rename its native-plugin.ini ({}), and {XHL_LOADS}, so the mod may still run from there",
            starts, reason_at(dst, e.message)) }),
    }
}

/// Kiln's copy of another version of a ShroudForge mod `dst` stays where it is, because the profile's version cannot be
/// placed (its Library entry is gone or unreadable, or its publication failed): it follows the profile's switch all the
/// same, by its marker and receipt alone. Off: switched off in ShroudForge's file, its XHL-Core ini set aside; on: its
/// ShroudForge switch stays as it is (the earlier version runs as it did), and its ini is where XHL-Core and ShroudForge
/// read it only while that switch is on ([`sf_plugin_ini`]).
fn sf_old_copy_follows(rep: &mut PlaceReport, receipts: &mut [Placement], xhl: &mut Option<bool>, game: &Path, dst: &Path, tag: String, on: bool) {
    if !on && crate::shroudforge::read_mod(dst).is_ok_and(|sf| sf.enabled) {
        match switch_copy(game, receipts, dst, false) {
            Ok(()) => rep.switched.push(tag.clone()),
            Err(e) => rep.warnings.push(format!("{tag}: its earlier copy in {} could not be switched off in ShroudForge's settings ({}), so \
                ShroudForge may still run it", dst.display(), reason_at(dst, e.message))),
        }
    }
    sf_plugin_ini(rep, xhl, game, dst, &tag, on, false);
}

/// For a ShroudForge copy that stays where it is when Kiln stops managing the game ([`unplace`]): the sentence about its
/// XHL-Core ini set aside while its mod was off ([`park_plugin_ini`]), which stays so. Empty: none is set aside.
fn parked_ini_note(dst: &Path) -> String {
    let Ok((inis, parked)) = plugin_ini_files(dst) else { return String::new() };
    let ([], [p]) = (inis.as_slice(), parked.as_slice()) else { return String::new() };
    let ini = parked_ini_name(p).unwrap_or(XHL_PLUGIN_INI);
    format!(". Its {ini} is renamed {p}, as it was while the mod was off, so XHL-Core does not load it; rename it back to {ini} to use \
        the mod with XHL-Core")
}

/// How [`still_runs`] starts for a mod the profile has off.
const OFF_IN_PROFILE: &str = "It is off in the profile";

/// What may still run from a copy activation leaves as it is. `on`: the profile has the mod on; `have` and `want`:
/// the copy's marker and the profile's entry. The profile's switch is not proof that the retained copy loads (its own
/// manifest may disable it, or its code may be missing). State the version difference without promising execution.
fn still_runs(kind: ModKind, on: bool, have: Option<&Marker>, want: Option<&Marker>) -> String {
    if !on {
        return match kind {
            ModKind::Set => format!("{OFF_IN_PROFILE}, but Kiln's SET plugin runs every mod in that folder."),
            ModKind::ShroudForge => format!("{OFF_IN_PROFILE}, but ShroudForge may still load it."),
            _ => format!("{OFF_IN_PROFILE}, but its own loader may still load it from there."),
        };
    }
    match (have, want) {
        (Some(h), Some(w)) if h.version != w.version => format!("It is on in the profile, but this copy is from version {}, not the requested version {}; its loader may still use it.", h.version, w.version),
        (Some(h), Some(w)) if h.hash != w.hash => format!("It is on in the profile, but this copy is not the profile's build of version {}; its loader may still use it.", w.version),
        _ => "It is on in the profile; this changed copy stays as it is, and its loader may still use it.".into(),
    }
}

/// A failed new copy has no retained folder; a failed update may leave the earlier copy running.
fn not_placed(rep: &mut PlaceReport, tag: String, dst: &Path, error: Error, runs: String) {
    if std::fs::symlink_metadata(dst).is_ok() {
        retain_runs(rep, tag, dst, error.message, runs);
    } else {
        rep.warnings.push(format!("{tag}: not placed in {}: {}", dst.display(), error.message));
    }
}

/// The marker Kiln's receipt for `path` names.
fn marker_at<'a>(receipts: &'a [Placement], path: &Path) -> Option<&'a Marker> {
    receipts.iter().find(|r| same_folder(&r.path, path)).map(|r| &r.marker)
}

/// A reason for keeping `path`, without the path an error message starts with (the path is shown beside it).
fn reason_at(path: &Path, message: String) -> String {
    message.strip_prefix(&format!("{}: ", path.display())).map(str::to_owned).unwrap_or(message)
}

/// Why a game-folder copy with these changed, missing or added code files stays.
fn changed_reason(files: &[String]) -> String {
    format!("files Kiln placed were changed or removed, or code was added ({}); Kiln neither updates nor removes it", some_names(files))
}

fn place_with(dirs: &DataDirs, profile: &crate::profile::Profile, game_dir: &Path, loaders: &[crate::own_loaders::OwnLoader],
              route: &Route) -> Result<PlaceReport> {
    let _lock = engine_lock(game_dir, &game_dir.join("kiln/state"))?;
    let mut rep = PlaceReport::default();
    let mut receipts = placements(game_dir)?;
    // a publication a stop left half done is finished or put back first
    rep.warnings.extend(recover_publications(game_dir, &mut receipts, route)?);
    // (a route change: Kiln's copies of ShroudForge-format mods leave the other route's folder)
    #[cfg(feature = "sfi-scan")]
    sweep_other_route(dirs, profile, game_dir, &mut receipts, &mut rep, route)?;
    let roots = Roots { data: &dirs.root, game: game_dir, route };
    // whether the game has XHL-Core ([`xhl_host`]): asked once, only for a folder XHL-Core would load
    let mut xhl_core: Option<bool> = None;
    for kind in [ModKind::ShroudForge, ModKind::Set] {
        let list = profile.mods.list(kind);
        let root = match kind {
            ModKind::ShroudForge => route.sf_mods(game_dir),
            _ => game_dir.join(SET_MODS),
        };
        refuse_symlink_path(game_dir, &root)?;
        let tag = |id: &str| format!("{}:{id}", kind.as_str());
        for m in list {
            // path_of validates id, version and hash before any destination is joined or touched.
            let src = crate::library::path_of(dirs, &crate::library::LibraryRef {
                kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() })?;
            let dst = root.join(&m.id);
            let want = Marker { format: 1, kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
            // A copy Kiln placed but may not touch now (the player edited its code) stays as it is and is reported. It
            // never stops the other mods, its own removal from the profile, or Play.
            let have = match owned(game_dir, &receipts, &dst, kind, &m.id) {
                Ok(h) => h,
                Err(e) => { retain_runs(&mut rep, tag(&m.id), &dst, e.message, still_runs(kind, m.enabled, marker_at(&receipts, &dst), Some(&want))); continue; }
            };
            if have.is_none() && (dst.exists() || (kind == ModKind::ShroudForge && crate::shroudforge::other_holder(&root, &src, &dst).is_some())) {
                own_folder(&mut rep, tag(&m.id), crate::shroudforge::other_holder(&root, &src, &dst).as_deref().filter(|_| !dst.exists()).unwrap_or(&dst), m.enabled, kind);
                continue; // In particular, never apply a ShroudForge switch to a player's folder.
            }
            if kind == ModKind::Set && !m.enabled {
                if let Some(h) = have {
                    let removed = (|| {
                        rep.kept_files.extend(keep_player_files(game_dir, &dst, kind, &m.id, &h.player)?);
                        remove_placement(game_dir, &mut receipts, &dst)
                    })();
                    match removed {
                        Ok(()) => rep.removed.push(tag(&m.id)),
                        Err(e) => retain_runs(&mut rep, tag(&m.id), &dst, e.message, still_runs(kind, false, None, None)),
                    }
                }
                continue;
            }
            if have.as_ref().is_some_and(|h| h.receipt.marker == want) {
                if kind == ModKind::ShroudForge {
                    // off: XHL-Core's ini first, whatever ShroudForge's file says (XHL-Core reads no switch)
                    if !m.enabled { sf_plugin_ini(&mut rep, &mut xhl_core, game_dir, &dst, &tag(&m.id), false, false); }
                    let switched = match crate::shroudforge::read_mod(&dst) {
                        Err(e) => {
                            retain_runs(&mut rep, tag(&m.id), &dst, format!("its ShroudForge settings cannot be read, so its switch was left as it is: {}", e.message), still_runs(kind, m.enabled, Some(&want), Some(&want)));
                            false
                        }
                        // also a copy that already has the wanted switch but waits for its fractions to be put back
                        // (an earlier Kiln's write): ShroudForge refuses the whole mod until the file is written again,
                        // and writing the switch does that (shroudforge::set_enabled)
                        Ok(sf) if sf.enabled != m.enabled || !sf.repair.is_empty() => match switch_copy(game_dir, &mut receipts, &dst, m.enabled) {
                            Err(e) => {
                                retain_runs(&mut rep, tag(&m.id), &dst, e.message, still_runs(kind, m.enabled, Some(&want), Some(&want)));
                                false
                            }
                            Ok(()) => {
                                if sf.enabled != m.enabled { rep.switched.push(tag(&m.id)); }
                                if !sf.repair.is_empty() {
                                    rep.warnings.push(format!("{}: repaired its settings file (an earlier Kiln wrote {} without the fraction, and ShroudForge refused the mod until now); your values are unchanged",
                                        tag(&m.id), sf.repair.join(", ")));
                                }
                                true
                            }
                        },
                        Ok(_) => true,
                    };
                    // on: back under its own name once ShroudForge runs the copy (a switch that failed keeps it aside)
                    if m.enabled { sf_plugin_ini(&mut rep, &mut xhl_core, game_dir, &dst, &tag(&m.id), true, false); }
                    if !switched { continue; }
                }
                rep.kept.push(tag(&m.id));
            } else {
                // a Library package the reader refuses (imported by an older Kiln with a laxer reader): ShroudForge would
                // refuse it too. It is not placed, the result names it, and the other mods go on.
                if kind == ModKind::ShroudForge && let Err(e) = crate::shroudforge::read_mod(&src) {
                    // Kiln's copy of another version stays in the game (inbox 86: the Library entry was gone): it follows
                    // the profile all the same, by its marker and receipt alone
                    let stays = match &have {
                        Some(h) => {
                            sf_old_copy_follows(&mut rep, &mut receipts, &mut xhl_core, game_dir, &dst, tag(&m.id), m.enabled);
                            format!(" Kiln's copy of version {} stays in {}, {}.", h.receipt.marker.version, dst.display(),
                                if m.enabled { "as it is" } else { "switched off" })
                        }
                        None => String::new(),
                    };
                    rep.warnings.push(format!("{}: version {} is not placed: its package files cannot be read ({}); ShroudForge would refuse them too.{stays}",
                        tag(&m.id), m.version, e.message));
                    continue;
                }
                let kept: Vec<_> = if kind == ModKind::ShroudForge && have.is_some() {
                    match crate::shroudforge::read_mod(&dst) {
                        Ok(sf) => sf.settings.into_iter().map(|s| (s.key, s.value)).collect(),
                        Err(e) => {
                            // Kiln's copy of another version stays: its XHL-Core ini follows the profile all the same
                            sf_plugin_ini(&mut rep, &mut xhl_core, game_dir, &dst, &tag(&m.id), m.enabled, false);
                            retain_runs(&mut rep, tag(&m.id), &dst, format!("its ShroudForge settings cannot be read, so version {} was not placed: {}", m.version, e.message), still_runs(kind, m.enabled, marker_at(&receipts, &dst), Some(&want)));
                            continue;
                        }
                    }
                } else { Vec::new() };
                // Library path/integrity failures keep their hard-refusal contract; publication and recovery I/O
                // failures belong to this mod, not to the rest of the profile.
                refuse_symlink_path(roots.data, &src)?;
                // The copy this one replaces has its XHL-Core ini under its own name again, so the values its plugin
                // wrote there go over to the new version (carry_in reads them there). The new copy then follows the
                // profile (below), and so does the old one when it stays.
                if kind == ModKind::ShroudForge && have.is_some() { let _ = unpark_plugin_ini(game_dir, &dst); }
                let kept_at = kept_dir(game_dir, kind, &m.id);
                let published = (|| {
                    let carry = match &have {
                        Some(h) => Some(Carry { from: &dst, entries: h.player.clone(), from_kept: false }),
                        None => kept_carry(game_dir, &kept_at, kind)?,
                    };
                    copy_in(roots, &src, &dst, &want, &kept, m.enabled, carry,
                        |receipt| put_placement(game_dir, &mut receipts, receipt))
                })();
                if kind == ModKind::ShroudForge && published.is_err() {
                    match marker(&dst) {
                        // the copy it was to replace stays
                        Some(mk) if have.as_ref().is_some_and(|h| h.receipt.marker == mk) =>
                            sf_old_copy_follows(&mut rep, &mut receipts, &mut xhl_core, game_dir, &dst, tag(&m.id), m.enabled),
                        // the new copy is in place with its receipt, and a later step failed (the kept files it took
                        // back could not be tidied): it follows the profile as a placed one does
                        Some(mk) if mk == want && receipts.iter().any(|r| same_folder(&r.path, &dst) && r.marker == want) =>
                            sf_plugin_ini(&mut rep, &mut xhl_core, game_dir, &dst, &tag(&m.id), m.enabled, false),
                        _ => {}
                    }
                }
                let (said, warned) = match published {
                    Ok(done) => done,
                    Err(e) if e.code == ErrorCode::HashMismatch => return Err(e),
                    Err(e) => {
                        not_placed(&mut rep, tag(&m.id), &dst, e, still_runs(kind, m.enabled, marker_at(&receipts, &dst), Some(&want)));
                        continue;
                    }
                };
                rep.kept_files.extend(said);
                rep.warnings.extend(warned);
                if kind == ModKind::ShroudForge { sf_plugin_ini(&mut rep, &mut xhl_core, game_dir, &dst, &tag(&m.id), m.enabled, false); }
                rep.placed.push(tag(&m.id));
            }
        }
        // Enumerate trusted receipts, never infer ownership by scanning arbitrary player folders.
        let unlisted: Vec<_> = receipts.iter().filter(|r| r.marker.kind == kind && in_folder(&r.path, &root)
            && !list.iter().any(|m| m.id == r.marker.id)).cloned().collect();
        for receipt in unlisted {
            let dst = &receipt.path;
            if !dst.exists() {
                if let Err(e) = remove_placement(game_dir, &mut receipts, dst) {
                    rep.warnings.push(format!("{}: could not clear its old placement receipt: {}", tag(&receipt.marker.id), e.message));
                }
                continue;
            }
            let have = match owned(game_dir, &receipts, dst, kind, &receipt.marker.id) {
                Ok(h) => h,
                Err(e) => { retain_runs(&mut rep, tag(&receipt.marker.id), dst, e.message, still_runs(kind, false, None, None)); continue; }
            };
            if kind == ModKind::Set {
                let removed = (|| {
                    if let Some(h) = &have {
                        rep.kept_files.extend(keep_player_files(game_dir, dst, kind, &receipt.marker.id, &h.player)?);
                    }
                    remove_placement(game_dir, &mut receipts, dst)
                })();
                match removed {
                    Ok(()) => rep.removed.push(tag(&receipt.marker.id)),
                    Err(e) => retain_runs(&mut rep, tag(&receipt.marker.id), dst, e.message, still_runs(kind, false, None, None)),
                }
                continue;
            }
            // (a copy with a receipt is Kiln's: `owned` refused any other above)
            if have.is_some() { sf_plugin_ini(&mut rep, &mut xhl_core, game_dir, dst, &tag(&receipt.marker.id), false, true); }
            match crate::shroudforge::read_mod(dst) {
                Err(e) => retain_runs(&mut rep, tag(&receipt.marker.id), dst,
                    format!("its ShroudForge settings cannot be read, so it was not switched off: {}", e.message), still_runs(kind, false, None, None)),
                Ok(sf) if sf.enabled => {
                    match switch_copy(game_dir, &mut receipts, dst, false) {
                        Ok(()) => rep.switched.push(tag(&receipt.marker.id)),
                        Err(e) => retain_runs(&mut rep, tag(&receipt.marker.id), dst, e.message, still_runs(kind, false, None, None)),
                    }
                }
                Ok(_) => {}
            }
        }
    }
    // Two passes over these kinds: first every kind's copies the profile no longer wants go, then the wanted ones are
    // placed. A folder one kind leaves (Auto Loot Plus Lite's settings) is then free for another kind (Full's EML part)
    // in the same activation, and the files a removed copy wrote are kept before its new copy looks for them.
    let kinds = || crate::own_loaders::PLACED_FOR_LOADER.into_iter().chain([ModKind::Native, ModKind::Xhl]);
    for (placing, kind) in [false, true].into_iter().flat_map(|placing| kinds().map(move |k| (placing, k))) {
        if run_folder(kind).is_some() {
            place_run_folder(dirs, profile, game_dir, roots, kind, placing, &mut receipts, &mut rep, route);
            continue;
        }
        let loader = crate::own_loaders::of_kind(loaders, kind).filter(|l| l.delivery == crate::own_loaders::Delivery::Placed);
        let root = loader.map(|l| l.root(game_dir));
        let list = profile.mods.list(kind);
        let tag = |id: &str| format!("{}:{id}", kind.as_str());
        if let Some(root) = &root {
            refuse_symlink_path(game_dir, root)?;
        }
        // ShroudForge may run the profile's EML mods (Kiln hosts it, or its own loader is installed; also when EML's own
        // proxy file is there, which under Wine or Proton loads only with a DLL override): it runs a package of its mods
        // folder only while the package's switch is on, so Kiln's copies there carry that switch (EML's own loader reads
        // only `launcher` from the file). Copies in another folder (a game-folder copy while ShroudForge reads a mods
        // folder configured elsewhere) are not its.
        let sf_root = (kind == ModKind::Eml && crate::own_loaders::shroudforge_runs_eml(loaders))
            .then(|| route.sf_mods(game_dir));
        // (the same folder as Windows names it: ShroudForge spells its folder `\\?\C:\…\mods` there, Kiln the game's `C:\…`)
        let sf_reads = |dst: &Path| sf_root.as_ref().is_some_and(|r| dst.parent().is_some_and(|p| sf_reads_parent(p, r, cfg!(windows))));
        let server = game_dir.join(crate::game::SERVER_EXE).is_file();
        // Where each enabled mod goes: `<game>/mods/<folder>` for an EML mod a native DLL reads there (always, with or
        // without EML's own loader), else the own loader's folder while that loader is installed.
        let mut targets: Vec<(&crate::profile::ProfileMod, PathBuf, PathBuf, bool)> = Vec::new();
        for m in list.iter().filter(|m| m.enabled) {
            let src = crate::library::path_of(dirs, &crate::library::LibraryRef {
                kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() })?;
            if kind == ModKind::Eml && crate::own_loaders::eml_needs_runtime(&src)
                && !crate::own_loaders::shroudforge_runs_eml(loaders) {
                // (under Kiln's interpreter: KILN_SHROUDFORGE=0 or no interpreter, and nothing is placed)
                if let Some(note) = route.runtime_note() {
                    rep.warnings.push(format!("{}: {note}", tag(&m.id)));
                } else
                if crate::own_loaders::shroudforge_env_off() {
                    rep.warnings.push(format!("{}: {}", tag(&m.id), crate::own_loaders::RUNTIME_ENV_OFF_NOTE));
                } else {
                    rep.warnings.push(format!("{}: needs ShroudForge's runtime, which is not available; its data was not applied, so the game is as without the mod. Install the ShroudForge component and activate again", tag(&m.id)));
                }
                continue;
            }
            // EMF's Lua mods run where EMF's lua mod reads their files, `<game>/emf/mods/<folder>/` ([`emf_lua_root`]),
            // with or without EMF's own loader
            let lua = if root.is_none() && kind == ModKind::Emf && crate::library::is_emf_lua(&src) {
                match emf_lua_root(game_dir, &m.id) {
                    Ok(r) => Some(r),
                    Err(e) => {
                        if placing { rep.warnings.push(format!("{}: not placed: {}", tag(&m.id), e.message)); }
                        continue;
                    }
                }
            } else { None };
            if kind != ModKind::Native && root.is_none() && lua.is_none() && game_folder_of(dirs, kind, m).is_none() { continue; }
            if kind == ModKind::Native {
                for folder in crate::library::native_settings_dirs(&src) {
                    let dst = game_dir.join(EML_GAME_MODS).join(folder.file_name().expect("settings folder"));
                    targets.push((m, folder, dst, true));
                }
                continue;
            }
            match (game_folder_of(dirs, kind, m), root.as_ref().or(lua.as_ref())) {
                (Some(folder), _) => targets.push((m, src, game_dir.join(EML_GAME_MODS).join(folder), true)),
                (None, Some(root)) => targets.push((m, src, root.join(&m.id), false)),
                (None, None) => {}
            }
        }
        // The player's own folder of an entry the profile has off, when it is an XHL-Core plugin folder: Kiln never removes
        // it, and XHL-Core loads it whatever the profile says. Said once per activation, as a safety note.
        if placing && matches!(kind, ModKind::Eml | ModKind::Xhl) {
            let mods = game_dir.join(EML_GAME_MODS);
            for m in list.iter().filter(|m| !m.enabled) {
                let Some(folder) = game_folder_of(dirs, kind, m) else { continue };
                let dst = mods.join(folder);
                let own = if std::fs::symlink_metadata(&dst).is_ok() { Some(dst.clone()) } else {
                    crate::library::path_of(dirs, &crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() })
                        .ok().and_then(|src| same_mod_elsewhere(&mods, kind, &src, &dst))
                };
                let Some(own) = own.filter(|p| std::fs::symlink_metadata(p).is_ok_and(|x| x.is_dir()) && has_xhl_plugin_ini(p)
                    && !receipts.iter().any(|r| same_folder(&r.path, p)) && !targets.iter().any(|(_, _, d, _)| d == p)) else { continue };
                if *xhl_core.get_or_insert_with(|| xhl_host(game_dir).available) { own_xhl_folder_off(&mut rep, tag(&m.id), &own); }
            }
        }
        // The player's own folder of an EML mod the profile has off, in the folder ShroudForge reads, with ShroudForge's
        // own switch on: Kiln never writes into it; what hosted ShroudForge does with it ([`own_off_in_shroudforge`]).
        if placing && kind == ModKind::Eml && let Some(root) = root.as_ref().filter(|_| sf_root.is_some()) {
            for m in list.iter().filter(|m| !m.enabled) {
                let dst = root.join(&m.id);
                let theirs = if dst.is_dir() {
                    matches!(owned(game_dir, &receipts, &dst, kind, &m.id), Ok(None)).then(|| dst.clone())
                } else {
                    crate::library::path_of(dirs, &crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() })
                        .ok().and_then(|src| same_mod_elsewhere(root, kind, &src, &dst))
                };
                let Some(own) = theirs.filter(|p| sf_reads(p) && crate::shroudforge::switched_off(p, server).is_none()
                    && !receipts.iter().any(|r| same_folder(&r.path, p))) else { continue };
                own_off_in_shroudforge(&mut rep, tag(&m.id), &own, false);
            }
        }
        for (m, src, dst, game_folder) in targets.iter().filter(|_| placing) {
            let want = Marker { format: 1, kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
            let dst = dst.clone();
            if *game_folder {
                let key = settings_key(kind, &m.id, &dst);
                let mods = game_dir.join(EML_GAME_MODS);
                let kept_at = kept_dir(game_dir, kind, &key);
                let mut from_stash = false;
                let (settings, carry) = match settings_changed(game_dir, &receipts, &dst, kind, &m.id) {
                    // nothing there to keep (a link in the way): the mod is not placed, and the result says why
                    Err(e) if std::fs::symlink_metadata(&dst).is_err() => {
                        rep.warnings.push(format!("{}: not placed in {}: {}", tag(&m.id), dst.display(), e.message));
                        continue;
                    }
                    Err(e) => { retain_runs(&mut rep, tag(&m.id), &dst, e.message, still_runs(kind, true, marker_at(&receipts, &dst), Some(&want))); continue; }
                    Ok(Mine::Yes(have, ..)) if have.marker == want => {
                        if sf_reads(&dst) { switch_on_eml_copy(game_dir, &mut receipts, &mut rep, tag(&m.id), &dst); }
                        rep.kept.push(tag(&m.id));
                        continue;
                    }
                    // another version: the new copy keeps the settings and the files the DLL or the player wrote into
                    // the old one
                    Ok(Mine::Yes(have, changed, added)) => match read_settings(&dst, &changed) {
                        Ok(settings) => {
                            // a ShroudForge file with the player's metadata edits: set aside, its values go over by themselves
                            let mut added = if changed.iter().any(|c| c == "extended.mod.json") { added } else { with_edited_extension(dirs, &dst, &have, added) };
                            // XHL-Core's ini naming a DLL this version does not ship: set aside like a file it ships itself
                            let (settings, held) = hold_back_plugin_ini(src, settings);
                            for (rel, dll) in held {
                                rep.warnings.push(format!("{}: your {rel} names {dll}, which version {} does not have, so it is kept in {KEPT_MOD_FILES}/{}/{key} \
                                    and the mod starts with this version's own", tag(&m.id), m.version, kind.as_str()));
                                added.push(rel);
                            }
                            (settings, (!added.is_empty()).then(|| Carry { from: &dst, entries: added, from_kept: false }))
                        }
                        Err(e) => { retain_runs(&mut rep, tag(&m.id), &dst, e.message, still_runs(kind, true, marker_at(&receipts, &dst), Some(&want))); continue; }
                    },
                    Ok(Mine::No) => {
                        own_eml_folder(&mut rep, tag(&m.id), &dst, sf_reads(&dst), server);
                        continue;
                    }
                    Ok(Mine::Changed(files)) => {
                        retain_runs(&mut rep, tag(&m.id), &dst, changed_reason(&files), still_runs(kind, true, marker_at(&receipts, &dst), Some(&want)));
                        continue;
                    }
                    Ok(Mine::Absent) => {
                        if let Some(theirs) = same_mod_elsewhere(&mods, kind, src, &dst) {
                            own_eml_folder(&mut rep, tag(&m.id), &theirs, sf_reads(&theirs), server);
                            continue;
                        }
                        // what it wrote before it was switched off: its settings in the stash, other files (and those of
                        // a copy whose receipt had no game-folder flag) in the kept folder. Unreadable ones stay there.
                        let settings = stashed_settings(game_dir, kind, &key).unwrap_or_else(|e| {
                            rep.warnings.push(format!("{}: its earlier settings in {} cannot be read ({}); they stay there and the mod starts with its own",
                                tag(&m.id), stash_dir(game_dir, kind, &key).display(), e.message));
                            Vec::new()
                        });
                        // XHL-Core's ini naming a DLL this version does not ship stays in the stash
                        let (settings, held) = hold_back_plugin_ini(src, settings);
                        for (rel, dll) in held {
                            rep.warnings.push(format!("{}: your earlier {rel} names {dll}, which version {} does not have, so it stays in {} \
                                and the mod starts with this version's own", tag(&m.id), m.version, stash_dir(game_dir, kind, &key).display()));
                        }
                        from_stash = !settings.is_empty();
                        let carry = kept_carry(game_dir, &kept_at, kind).unwrap_or_else(|e| {
                            rep.warnings.push(format!("{}: the files it wrote earlier in {} cannot be read ({}); they stay there",
                                tag(&m.id), kept_at.display(), e.message));
                            None
                        });
                        (settings, carry)
                    }
                };
                refuse_symlink_path(roots.data, src)?;
                let sf = sf_reads(&dst);
                let values = if sf { sf_settings(&dst) } else { Vec::new() };
                let (said, warned) = match copy_in_with(roots, src, &dst, &want, &values, true, carry, &settings, Some(&key), sf,
                    |receipt| put_placement(game_dir, &mut receipts, receipt)) {
                    Ok(done) => done,
                    Err(e) if e.code == ErrorCode::HashMismatch => return Err(e),
                    Err(e) => {
                        not_placed(&mut rep, tag(&m.id), &dst, e, still_runs(kind, true, marker_at(&receipts, &dst), Some(&want)));
                        continue;
                    }
                };
                rep.kept_files.extend(said);
                rep.warnings.extend(warned);
                // said, since a mod removed from the Library and added again gets them back too
                let names: Vec<String> = settings.iter().filter(|(rel, bytes)| !(kind == ModKind::Eml && rel == "extended.mod.json"
                    && std::str::from_utf8(bytes).is_ok_and(bare_eml_switch))).map(|(rel, _)| rel.clone()).collect();
                if from_stash && !names.is_empty() {
                    rep.kept_files.push(format!("{}: put back its runtime settings ({}) from {}, as they were when the mod was last switched off \
                        or removed", tag(&m.id), some_names(&names), stash_dir(game_dir, kind, &key).display()));
                }
                // a whole extended.mod.json carried as the player's settings file holds the old copy's switch; a package
                // ShroudForge cannot read got none, and this says why
                if sf { switch_on_eml_copy(game_dir, &mut receipts, &mut rep, tag(&m.id), &dst); }
                // tidying the stash never undoes a placed copy (an unreadable stash was reported above)
                if !settings.is_empty() && let Err(e) = drop_stash(game_dir, kind, &key, &settings) {
                    rep.warnings.push(format!("{}: the settings that went back stay in {} too: {}", tag(&m.id), stash_dir(game_dir, kind, &key).display(), e.message));
                }
                let stash = stash_dir(game_dir, kind, &key);
                if stash.is_dir() {
                    rep.kept_files.push(format!("{}: earlier settings and recovery files remain in {}", tag(&m.id), stash.display()));
                }
                rep.placed.push(tag(&m.id));
                continue;
            }
            // A copy whose library files the player edited is not Kiln's to replace (files the mod added are fine).
            let have = match owned(game_dir, &receipts, &dst, kind, &m.id) {
                Ok(h) => h,
                Err(e) => { retain_runs(&mut rep, tag(&m.id), &dst, e.message, still_runs(kind, true, marker_at(&receipts, &dst), Some(&want))); continue; }
            };
            if have.is_none() && dst.exists() {
                own_eml_folder(&mut rep, tag(&m.id), &dst, sf_reads(&dst), server);
                continue;
            }
            if have.as_ref().is_some_and(|h| h.receipt.marker == want) {
                if sf_reads(&dst) { switch_on_eml_copy(game_dir, &mut receipts, &mut rep, tag(&m.id), &dst); }
                rep.kept.push(tag(&m.id));
                continue;
            }
            let root = dst.parent().expect("own loader folder").to_path_buf();
            if let Some(theirs) = same_mod_elsewhere(&root, kind, src, &dst).filter(|_| have.is_none()) {
                own_eml_folder(&mut rep, tag(&m.id), &theirs, sf_reads(&theirs), server);
                continue;
            }
            refuse_symlink_path(roots.data, src)?;
            let kept_at = kept_dir(game_dir, kind, &m.id);
            let sf = sf_reads(&dst);
            let values = if sf && have.is_some() { sf_settings(&dst) } else { Vec::new() };
            let published = (|| {
                let carry = match &have {
                    Some(h) => Some(Carry { from: &dst, entries: with_edited_extension(dirs, &dst, &h.receipt, h.player.clone()), from_kept: false }),
                    None => kept_carry(game_dir, &kept_at, kind)?,
                };
                copy_in_with(roots, src, &dst, &want, &values, true, carry, &[], None, sf,
                    |receipt| put_placement(game_dir, &mut receipts, receipt))
            })();
            let (said, warned) = match published {
                Ok(done) => done,
                Err(e) if e.code == ErrorCode::HashMismatch => return Err(e),
                Err(e) => {
                    not_placed(&mut rep, tag(&m.id), &dst, e, still_runs(kind, true, marker_at(&receipts, &dst), Some(&want)));
                    continue;
                }
            };
            rep.kept_files.extend(said);
            rep.warnings.extend(warned);
            if sf { switch_on_eml_copy(game_dir, &mut receipts, &mut rep, tag(&m.id), &dst); }
            rep.placed.push(tag(&m.id));
        }
        // Kiln's copies the profile does not want there (switched off, gone from the profile, no loader, another folder).
        // XHL-Core's copies in kiln/chain are place_xhl_core_copies' below.
        let stale: Vec<_> = receipts.iter().filter(|r| !placing && r.marker.kind == kind && !is_xhl_core_copy(game_dir, r)
            && !targets.iter().any(|(m, _, dst, _)| same_folder(&r.path, &dst) && m.id == r.marker.id)).cloned().collect();
        for receipt in stale {
            let dst = &receipt.path;
            let id = &receipt.marker.id;
            if let Err(e) = check_placement_path(game_dir, &receipt, route) {
                retain(&mut rep, tag(id), dst, e.message);
                continue;
            }
            if !dst.exists() {
                if let Err(e) = remove_placement(game_dir, &mut receipts, dst) {
                    rep.warnings.push(format!("{}: could not clear its old placement receipt: {}", tag(&receipt.marker.id), e.message));
                }
                continue;
            }
            if receipt.game_folder {
                // Its DLL's settings and files wait for the mod to come back. The copy goes so a drop-in scan cannot run it.
                let key = settings_key(kind, id, dst);
                // XHL-Core loads an EML package that is its plugin too whatever ShroudForge's switch says: its folder goes
                // even with the player's ShroudForge values in it, and its extended.mod.json waits with its settings
                let xhl = kind == ModKind::Eml && has_xhl_plugin_ini(dst);
                match settings_changed(game_dir, &receipts, dst, kind, id) {
                    Ok(Mine::Yes(..)) if kind == ModKind::Eml && !xhl && keep_sf_values(dirs, game_dir, &mut receipts, &mut rep, tag(id), dst).is_some() => continue,
                    Ok(Mine::Yes(_, mut changed, added)) => {
                        if xhl && !changed.iter().any(|c| c == "extended.mod.json")
                            && receipts.iter().find(|r| same_folder(&r.path, &dst)).is_some_and(|r| sf_values_changed(dirs, dst, r)) {
                            changed.push("extended.mod.json".into());
                        }
                        let files = match read_settings(dst, &changed) {
                            Ok(files) => files,
                            Err(e) => { retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None)); continue; }
                        };
                        if let Err(e) = stash_settings(game_dir, kind, &key, &files) {
                            retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None));
                            continue;
                        }
                        if !files.is_empty() {
                            rep.kept_files.push(format!("{}: kept runtime settings ({}) in {}; they return when the mod is enabled again",
                                tag(id), some_names(&changed), stash_dir(game_dir, kind, &key).display()));
                        }
                        match keep_player_files(game_dir, dst, kind, &key, &added) {
                            Ok(said) => rep.kept_files.extend(said),
                            Err(e) => { retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None)); continue; }
                        }
                    }
                    Ok(Mine::Changed(files)) => { retain_runs(&mut rep, tag(id), dst, changed_reason(&files), still_runs(kind, false, None, None)); continue; }
                    Ok(_) => { retain_runs(&mut rep, tag(id), dst, "placement ownership could not be verified (its marker is not the receipt's)", still_runs(kind, false, None, None)); continue; }
                    Err(e) => { retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None)); continue; }
                }
            } else {
                let have = match owned(game_dir, &receipts, dst, kind, id) {
                    Ok(Some(h)) => h,
                    Ok(None) => { retain_runs(&mut rep, tag(id), dst, "placement ownership could not be verified", still_runs(kind, false, None, None)); continue; }
                    Err(e) => { retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None)); continue; }
                };
                if kind == ModKind::Eml && keep_sf_values(dirs, game_dir, &mut receipts, &mut rep, tag(id), dst).is_some() { continue; }
                match keep_player_files(game_dir, dst, kind, id, &have.player) {
                    Ok(said) => rep.kept_files.extend(said),
                    Err(e) => { retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None)); continue; }
                }
            }
            match remove_placement(game_dir, &mut receipts, dst) {
                Ok(()) => rep.removed.push(tag(id)),
                Err(e) => retain_runs(&mut rep, tag(id), dst, e.message, still_runs(kind, false, None, None)),
            }
        }
    }
    // XHL-Core named dinput8.dll runs from its copy under its own name (xhl_core_chain_dlls)
    place_xhl_core_copies(dirs, profile, game_dir, &mut receipts, &mut rep, true)?;
    writable_placed_files(game_dir, &receipts);
    Ok(rep)
}

/// Makes the files Kiln placed writable by the player where a copy placed before 0.2.0-dev.29.18 (or a folder taken over
/// with [`adopt`]) holds them read-only ([`crate::util::make_writable`]): the files each receipt lists, in each copy
/// whose marker is still the receipt's. Files the mod or the player added are left as they are (a player may keep a
/// settings file read-only on purpose). Best effort: a file that cannot be changed stays as it is.
fn writable_placed_files(game: &Path, receipts: &[Placement]) {
    for r in receipts {
        if !r.path.is_dir() || marker(&r.path).as_ref() != Some(&r.marker) { continue; }
        for rel in r.files.keys().filter(|rel| !rel.ends_with('/')) {
            let path = r.path.join(rel);
            if refuse_symlink_path(game, &path).is_ok() { let _ = crate::util::make_writable(&path); }
        }
    }
}

// ---- Greeneye and Flame mods: always in <game>/<run folder>/<library id>/ ----

/// Greeneye mods are copied to `<game>/greeneye/<library id>/` ([`GREENEYE_MODS`]), Flame mods to
/// `<game>/mods/<library id>/` ([`FLAME_MODS`]), with or without the engine's own loader: they read and write their own
/// files in that folder (Greeneye: settings and logs in the folder its API names; Flame: `sigs\`, `symbols\`, logs,
/// notice and settings in `<game>\mods\<id>\` wherever its DLL was loaded from). One mod that cannot be placed (its
/// Library entry changed or unreadable, a linked folder, an I/O error) never stops the rest of the placement, the profile
/// switch or Play: the profile names its Library entry, as before dev.24 ([`game_path_of`] names only a copy whose
/// receipt is current), and the result says why. A copy that stays (the player edited it, it could not be updated or
/// removed) is in [`PlaceReport::retained`], since the engine's own loader may still run it; a mod with no copy there
/// is in [`PlaceReport::warnings`]. An id that is no safe Windows folder name ([`is_game_folder_name`]) is not placed
/// either. Copies of mods switched off or gone from the profile are removed, the files the mod wrote kept in
/// [`kept_dir`]. A player's folder under the mod's name stays theirs ([`PlaceReport::own`]); for Flame, a folder there
/// that only holds files a mod wrote (no manifest, no code: [`written_files_only`]) takes Kiln's copy and keeps them.
#[allow(clippy::too_many_arguments)]
fn place_run_folder(dirs: &DataDirs, profile: &crate::profile::Profile, game_dir: &Path, roots: Roots, kind: ModKind, placing: bool,
                    receipts: &mut Vec<Placement>, rep: &mut PlaceReport, route: &Route) {
    let root = game_dir.join(run_folder(kind).expect("a kind with a run folder"));
    let list = profile.mods.list(kind);
    let tag = |id: &str| format!("{}:{id}", kind.as_str());
    // a copy that stays where it is, or a mod without one: the mod runs from its Library entry either way
    let kept = |rep: &mut PlaceReport, id: &str, dst: &Path, why: &str| {
        if std::fs::symlink_metadata(dst).is_ok() {
            retain(rep, tag(id), dst, why);
        } else {
            rep.warnings.push(format!("{}: not placed in {}: {why}; it runs from the Library", tag(id), dst.display()));
        }
    };
    if let Err(e) = refuse_symlink_path(game_dir, &root) {
        // nothing is read or written through a linked folder
        for m in list.iter().filter(|m| placing && m.enabled) {
            rep.warnings.push(format!("{}: not placed in {}: {}; it runs from the Library", tag(&m.id), root.display(), e.message));
        }
        return;
    }
    // Join the shared removal pass before any engine takes a folder another engine is releasing.
    let wanted: Vec<PathBuf> = list.iter().filter(|m| m.enabled && is_game_folder_name(&m.id)).map(|m| root.join(&m.id)).collect();
    for m in list.iter().filter(|m| placing && m.enabled) {
        if !is_game_folder_name(&m.id) {
            rep.warnings.push(format!("{}: not placed: the id is no folder name Windows can hold; it runs from the Library", tag(&m.id)));
            continue;
        }
        let dst = root.join(&m.id);
        if let Err(e) = place_run_folder_one(dirs, game_dir, roots, kind, receipts, rep, m, &root, &dst) {
            kept(rep, &m.id, &dst, &e.message);
        }
    }
    let stale: Vec<Placement> = receipts.iter()
        .filter(|r| !placing && r.marker.kind == kind && !r.game_folder && !wanted.iter().any(|path| same_folder(path, &r.path))).cloned().collect();
    for receipt in stale {
        if let Err(e) = remove_run_folder_copy(game_dir, receipts, rep, &receipt, route) {
            kept(rep, &receipt.marker.id, &receipt.path, &e.message);
        }
    }
}

/// Top-level files that make a folder in the game's `mods` a mod of some engine (EML, ShroudForge, Flame, Shroudtopia,
/// Enshwick, XHL-Core) or Kiln's copy: a folder with one is never taken for files a mod only wrote.
const MOD_MANIFESTS: [&str; 9] = ["mod.json", "kiln.mod.json", "native.json", "flame.json", "shroudtopia.json", "pack.toml", "extended.mod.json", XHL_PLUGIN_INI, MARKER];

/// The files of `dst`, a folder at a Flame mod's place in `<game>/mods/` that no receipt names, when it holds no mod:
/// only files a mod wrote there. Creative Mode makes `<game>\mods\creative\` and writes `logs\` and `notice.txt` into it
/// even when its DLL runs from elsewhere (Kiln 0.2.0-dev.23 ran it from the Library), so that folder holds no flame.json.
/// None: a manifest of any engine ([`MOD_MANIFESTS`]), code ([`is_game_code`]), a link or anything that is no regular
/// file is in it (a mod, or something else of the player's), or it cannot be read.
fn written_files_only(dst: &Path) -> Option<Vec<String>> {
    let names: Vec<String> = std::fs::read_dir(dst).ok()?.map(|e| e.map(|e| e.file_name().to_string_lossy().into_owned()))
        .collect::<std::io::Result<_>>().ok()?;
    if names.iter().any(|n| MOD_MANIFESTS.iter().any(|m| m.eq_ignore_ascii_case(n))) { return None; }
    let files = placement_files(dst, ModKind::Flame).ok()?;
    if files.keys().any(|rel| is_game_code(rel)) { return None; }
    Some(files.into_keys().filter(|rel| !rel.ends_with('/')).collect())
}

#[allow(clippy::too_many_arguments)]
fn place_run_folder_one(dirs: &DataDirs, game_dir: &Path, roots: Roots, kind: ModKind, receipts: &mut Vec<Placement>,
                        rep: &mut PlaceReport, m: &crate::profile::ProfileMod, root: &Path, dst: &Path) -> Result<()> {
    let tag = format!("{}:{}", kind.as_str(), m.id);
    let src = crate::library::path_of(dirs, &crate::library::LibraryRef {
        kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() })?;
    let want = Marker { format: 1, kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    // a copy whose library files the player edited is not Kiln's to replace (files the mod added are fine)
    let have = match owned(game_dir, receipts, dst, kind, &m.id) {
        Ok(h) => h,
        Err(e) if e.code == ErrorCode::Refused => {
            retain(rep, tag, dst, e.message);
            return Ok(());
        }
        Err(e) => return Err(e),
    };
    // Flame: the files a mod wrote into its folder while it ran from elsewhere are the player's, and the folder is the
    // one the mod reads: Kiln's copy goes into it and they stay in it (never a folder another receipt names)
    let written = (have.is_none() && kind == ModKind::Flame && dst.is_dir() && !receipts.iter().any(|r| same_folder(&r.path, &dst)))
        .then(|| written_files_only(dst)).flatten();
    if have.is_none() && dst.exists() && written.is_none() {
        rep.own.push(tag);
        return Ok(());
    }
    if have.as_ref().is_some_and(|h| h.receipt.marker == want) {
        rep.kept.push(tag);
        return Ok(());
    }
    if have.is_none() && same_mod_elsewhere(root, kind, &src, dst).is_some() {
        rep.own.push(tag);
        return Ok(());
    }
    let Some(split) = split_runtime_files(dirs, game_dir, kind, m, &src)? else {
        return Err(Error::new(ErrorCode::HashMismatch,
            "its Library entry differs from the import in a file of the mod itself, so it runs from the Library"));
    };
    let kept_at = kept_dir(game_dir, kind, &m.id);
    let published = (|| {
        let carry = match (&have, &written) {
            (Some(h), _) => Some(Carry { from: dst, entries: h.player.clone(), from_kept: false }),
            // the folder's files join what is kept for this mod already (a kept file of the same name is parked beside
            // them, never dropped), and all of them come back together
            (None, Some(files)) => {
                copy_entries(game_dir, dst, &kept_at, &files.iter().collect::<Vec<_>>(), true)?;
                kept_carry(game_dir, &kept_at, kind)?
            }
            (None, None) => kept_carry(game_dir, &kept_at, kind)?,
        };
        // the new receipt list is written first and only then taken: a failed write leaves the list as on disk, so a
        // later save of this run cannot record a copy that was rolled back
        copy_in(roots, &src, dst, &want, &[], true, carry, |receipt| {
            let mut next = receipts.clone();
            next.retain(|r| !same_folder(&r.path, &dst));
            next.push(receipt.clone());
            save_placements(game_dir, &next)?;
            *receipts = next;
            Ok(())
        })
    })();
    let (said, warned) = match published {
        Ok(done) => done,
        Err(e) => {
            // not placed: the mod runs from its Library entry, so what was split off it goes back there
            if let Err(back) = unsplit(dirs, game_dir, kind, &m.id, &src, &split) {
                return Err(Error::new(e.code, format!("{}; and the files it wrote could not go back into its Library entry ({}): \
                    they are in {}", e.message, back.message, kept_at.display())));
            }
            return Err(e);
        }
    };
    if let Some(files) = written.filter(|f| !f.is_empty()) {
        rep.kept_files.push(format!("{tag}: {} held only files the mod wrote there earlier ({}); Kiln placed the mod in that \
            folder, where it reads its own files, and they stay in it", dst.display(), some_names(&files)));
    }
    rep.kept_files.extend(said);
    rep.warnings.extend(warned);
    rep.placed.push(tag);
    Ok(())
}

fn remove_run_folder_copy(game_dir: &Path, receipts: &mut Vec<Placement>, rep: &mut PlaceReport, receipt: &Placement, route: &Route)
                          -> Result<()> {
    check_placement_path(game_dir, receipt, route)?;
    let kind = receipt.marker.kind;
    let dst = &receipt.path;
    let tag = format!("{}:{}", kind.as_str(), receipt.marker.id);
    // the list without this receipt, taken only once it is written (see place_run_folder_one)
    let without = || receipts.iter().filter(|r| !same_folder(&r.path, &dst)).cloned().collect::<Vec<_>>();
    if !dst.exists() {
        let next = without();
        save_placements(game_dir, &next)?;
        *receipts = next;
        return Ok(());
    }
    let have = match owned(game_dir, receipts, dst, kind, &receipt.marker.id) {
        Ok(Some(h)) => h,
        Ok(None) => return Err(Error::new(ErrorCode::Refused, "placement ownership could not be verified")),
        Err(e) if e.code == ErrorCode::Refused => {
            retain_off(rep, tag, dst, e.message, true);
            return Ok(());
        }
        Err(e) => return Err(e),
    };
    rep.kept_files.extend(keep_player_files(game_dir, dst, kind, &receipt.marker.id, &have.player)?);
    let next = without();
    remove_copy(game_dir, dst, || save_placements(game_dir, &next))?;
    *receipts = next;
    rep.removed.push(tag);
    Ok(())
}

// ---- EML mods a native DLL reads in the game's mods folder (ImportRecord::game_folder) ----

/// The folder those EML mods are placed in, relative to the game.
pub const EML_GAME_MODS: &str = "mods";

/// The original `<game>/mods/` folder name of a native-related EML mod or external XHL companion, from its import record.
pub fn game_folder_of(dirs: &DataDirs, kind: ModKind, m: &crate::profile::ProfileMod) -> Option<String> {
    if !matches!(kind, ModKind::Eml | ModKind::Xhl) { return None; }
    let r = crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    crate::library::record(dirs, &r).ok()?.game_folder.filter(|f| is_game_folder_name(f))
}

/// The actual folder the profile runs: a pre-existing hand installation of the same mod wins over creating a duplicate.
/// A hand installation's name need not pass [`is_game_folder_name`]: Copy mode then keeps the kiln/profiles copy
/// (profile::render checks the name before it writes `../mods/<folder>`).
/// Greeneye and Flame: Kiln's copy in `<game>/greeneye/<id>/` or `<game>/mods/<id>/` ([`run_folder`]) once [`place`]
/// has made it for this version (its receipt and marker name it), else None (the Library entry: a folder the player put
/// there, a play-once version, a switched-off mod).
/// EMF: an enabled Lua mod's copy in `<game>/emf/mods/` ([`emf_lua_path`]); None for EMF's DLL mods, which run from the
/// Library.
pub fn game_path_of(dirs: &DataDirs, kind: ModKind, m: &crate::profile::ProfileMod, game: &Path) -> Option<PathBuf> {
    if kind == ModKind::Emf {
        return emf_lua_path(dirs, m, game);
    }
    if let Some(folder) = run_folder(kind) {
        if !m.enabled || !is_game_folder_name(&m.id) { return None; }
        let dst = game.join(folder).join(&m.id);
        let want = Marker { format: 1, kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
        let placed = placements(game).ok()?.iter().any(|r| same_folder(&r.path, &dst) && r.marker == want);
        return (placed && marker(&dst).as_ref() == Some(&want)).then_some(dst);
    }
    let root = game.join(EML_GAME_MODS);
    let dst = root.join(game_folder_of(dirs, kind, m)?);
    if dst.exists() { return Some(dst); }
    let r = crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    let src = crate::library::path_of(dirs, &r).ok()?;
    Some(same_mod_elsewhere(&root, kind, &src, &dst).unwrap_or(dst))
}

// ---- EMF Lua mods: always in <game>/emf/mods/<library id>/ ----

/// EMF's mods folder, relative to the game: where EMF's `lua` mod reads the files of every Lua mod. It finds a Lua mod
/// by the folder name EMF's core reports for it (`emf\mods\<folder>\`), never by a path, so a Lua mod in the Library
/// does not run: activation copies an enabled one to `<game>/emf/mods/<library id>/` with its marker, with or without
/// EMF's own loader ([`place`]), and the profile names that copy ([`game_path_of`]). EMF's DLL mods still run from the
/// Library.
pub const EMF_MODS: &str = "emf/mods";

/// The folder Kiln's copy of the EMF Lua mod `id` goes into ([`EMF_MODS`]), when nothing stands in the way: no link on the
/// way, and an id Windows can hold as a folder name.
fn emf_lua_root(game: &Path, id: &str) -> Result<PathBuf> {
    let root = game.join(EMF_MODS);
    refuse_symlink_path(game, &root)?;
    if !is_game_folder_name(id) {
        return Err(Error::invalid("the id is no folder name Windows can hold, and EMF's lua mod reads Lua mods only from emf/mods"));
    }
    Ok(root)
}

/// Where the profile's enabled EMF Lua mod `m` runs: the folder `<game>/emf/mods/<id>/` when it holds that Lua mod (its
/// manifest id), whoever's it is: Kiln's copy once [`place`] has made it, or a folder activation leaves as it is there
/// (the player's own, a copy whose first placement stopped before its receipt, Kiln's copy the player edited), since
/// EMF's lua mod reads Lua mods only there; else the player's own folder of the same mod under another name, which
/// activation leaves as it is and places nothing beside. None for an EMF DLL mod, a mod switched off, or a Lua mod with
/// neither (the Library entry, which EMF's lua mod does not find; the activation's result says why it was not placed).
fn emf_lua_path(dirs: &DataDirs, m: &crate::profile::ProfileMod, game: &Path) -> Option<PathBuf> {
    if !m.enabled {
        return None;
    }
    let r = crate::library::LibraryRef { kind: ModKind::Emf, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    let src = crate::library::path_of(dirs, &r).ok()?;
    if !crate::library::is_emf_lua(&src) {
        return None;
    }
    let root = emf_lua_root(game, &m.id).ok()?;
    let dst = root.join(&m.id);
    let id = manifest_id_raw(&src)?;
    let holds = |p: &Path| !p.is_symlink() && p.is_dir() && crate::library::is_emf_lua(p)
        && manifest_id_raw(p).is_some_and(|o| o.eq_ignore_ascii_case(&id));
    if holds(&dst) {
        return Some(dst);
    }
    // under another name only a folder that is no copy of Kiln's, as for placing (same_mod_elsewhere)
    let mut others: Vec<PathBuf> = std::fs::read_dir(&root).ok()?.flatten().map(|e| e.path()).filter(|p| *p != dst).collect();
    others.sort();
    others.into_iter().find(|p| holds(p) && !marker(p).is_some_and(|k| k.kind == ModKind::Emf))
}

/// Kiln 0.2.0-dev.23 and earlier ran Greeneye mods from their Library entry, and a Greeneye mod writes its settings and
/// logs into its own folder, so such an entry no longer matches its kdh1 and could not be placed ("library hash
/// mismatch"). What the mod wrote are the newest files: when leaving out the newest few (at most 64) gives exactly the
/// imported size and kdh1, those files move to [`kept_dir`], from where the placement carries them into the game-folder
/// copy, and the entry is as imported again. Some(moved files, relative): empty when the entry is as imported. None: the
/// entry differs in a file of the mod itself, or the kept folder already holds a file of one of those names; nothing
/// moves. When the placement then fails, [`unsplit`] puts them back.
fn split_runtime_files(dirs: &DataDirs, game: &Path, kind: ModKind, m: &crate::profile::ProfileMod, src: &Path) -> Result<Option<Vec<String>>> {
    if crate::hash::dirhash(src)? == m.hash { return Ok(Some(Vec::new())); }
    let r = crate::library::LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
    refuse_symlink_path(&dirs.root, src)?;
    let Some(rels) = crate::library::own_output(src, &crate::library::record(dirs, &r)?)? else { return Ok(None) };
    if rels.is_empty() { return Ok(Some(Vec::new())); }
    let kept = kept_dir(game, kind, &m.id);
    // never park a kept file here: what is already kept for this mod is its own and stays as it is
    if rels.iter().any(|rel| std::fs::symlink_metadata(kept.join(rel)).is_ok()) { return Ok(None); }
    let mut moved: Vec<String> = Vec::new();
    for rel in &rels {
        let step = (|| -> Result<()> {
            let from = src.join(rel);
            let to = kept.join(rel);
            refuse_symlink_path(&dirs.root, &from)?;
            refuse_symlink_path(game, &to)?;
            if let Some(parent) = to.parent() {
                refuse_symlink_path(game, parent)?;
                std::fs::create_dir_all(parent).map_err(io_at(parent, "creating"))?;
            }
            std::fs::copy(&from, &to).map_err(io_at(&from, "keeping"))?;
            std::fs::remove_file(&from).map_err(io_at(&from, "removing"))
        })();
        if let Err(e) = step {
            unsplit(dirs, game, kind, &m.id, src, &moved)?;
            return Err(e);
        }
        moved.push(rel.clone());
    }
    if crate::hash::dirhash(src)? != m.hash {
        unsplit(dirs, game, kind, &m.id, src, &moved)?;
        return Err(Error::new(ErrorCode::HashMismatch, format!("{}: library hash mismatch after keeping the mod's own files", src.display())));
    }
    Ok(Some(moved))
}

/// Puts the files [`split_runtime_files`] moved to [`kept_dir`] back into the Library entry `src` (a placement that
/// failed after the split: the mod runs from that entry again, with its own files).
fn unsplit(dirs: &DataDirs, game: &Path, kind: ModKind, id: &str, src: &Path, moved: &[String]) -> Result<()> {
    if moved.is_empty() { return Ok(()); }
    let kept = kept_dir(game, kind, id);
    for rel in moved {
        let from = kept.join(rel);
        let to = src.join(rel);
        refuse_symlink_path(game, &from)?;
        refuse_symlink_path(&dirs.root, &to)?;
        if let Some(parent) = to.parent() { std::fs::create_dir_all(parent).map_err(io_at(parent, "creating"))?; }
        std::fs::copy(&from, &to).map_err(io_at(&from, "putting back"))?;
    }
    prune_kept(game, &kept, moved)
}

// One native package can carry several settings folders; their config.txt files must not share a stash.
fn settings_key(kind: ModKind, id: &str, dst: &Path) -> String {
    if kind == ModKind::Native { format!("{id}/{}", dst.file_name().expect("settings folder").to_string_lossy()) }
    else { id.to_string() }
}

/// Whose is a game-folder copy, and what in it changed since Kiln placed it.
enum Mine {
    /// Kiln's (its receipt and its marker agree), with what the DLL or the player wrote since (relative, '/'
    /// separated): the settings files changed or added ([`is_game_settings_file`], and XHL-Core's ini while it still
    /// names Kiln's DLL: [`plugin_ini_is_setting`]), then the other files added that
    /// are no code ([`is_game_code`]), such as a log or a cache the DLL writes beside itself.
    Yes(Placement, Vec<String>, Vec<String>),
    /// There, and not Kiln's: the player's own folder, or one whose marker is not the receipt's.
    No,
    /// Kiln's marker still matches, but code, the manifest or another file Kiln placed changed or went missing, or
    /// code was added (these files): leave it intact.
    Changed(Vec<String>),
    Absent,
}

fn settings_changed(game: &Path, receipts: &[Placement], dst: &Path, kind: ModKind, id: &str) -> Result<Mine> {
    refuse_symlink_path(game, dst)?;
    if !dst.exists() { return Ok(Mine::Absent); }
    let Some(receipt) = receipts.iter().find(|r| same_folder(&r.path, &dst) && r.marker.kind == kind && r.marker.id == id) else { return Ok(Mine::No) };
    let receipt = &current_receipt(dst, receipt);
    if receipt.marker.format != 1 || !crate::manifest::is_mod_id(&receipt.marker.id) || marker(dst).as_ref() != Some(&receipt.marker) {
        return Ok(Mine::No);
    }
    let (settings, added, code) = game_folder_changes(dst, receipt)?;
    if !code.is_empty() { return Ok(Mine::Changed(code)); }
    Ok(Mine::Yes(receipt.clone(), settings, added))
}

/// What changed in the game-folder copy `dst` since Kiln placed it as `receipt` (as [`current_receipt`] reads it), by
/// the rules [`Mine::Yes`] and [`Mine::Changed`] name: (the settings files changed or added, the other files added that
/// are no code, the code or manifests changed, added or removed). Placement and the recovery of a stopped
/// publication ([`holds_receipt`]) read a copy the same way.
fn game_folder_changes(dst: &Path, receipt: &Placement) -> Result<(Vec<String>, Vec<String>, Vec<String>)> {
    let now = placement_files(dst, receipt.marker.kind)?;
    let (mut settings, mut added, mut code) = (Vec::new(), Vec::new(), Vec::new());
    // ShroudForge's switch made by hand in a copy Kiln left without it: Kiln's own file, not a setting of the player's
    let adopted = adopted_switch(dst, receipt);
    for (rel, _) in now.iter().filter(|(rel, hash)| !rel.ends_with('/') && receipt.files.get(*rel) != Some(*hash)
        && !(adopted && rel.as_str() == "extended.mod.json")) {
        if is_game_settings_file(rel) || plugin_ini_is_setting(dst, rel, receipt, &now) {
            settings.push(rel.clone());
        } else if !receipt.files.contains_key(rel) && !is_game_code(rel) {
            added.push(rel.clone());
        } else {
            code.push(rel.clone());
        }
    }
    // Receipt ownership never authorizes throwing away player edits to code or manifests, including removed files.
    code.extend(receipt.files.keys().filter(|rel| !rel.ends_with('/') && !now.contains_key(*rel) && !is_game_settings_file(rel)).cloned());
    Ok((settings, added, code))
}

/// The copy at `path` is the one `receipt` describes, with nothing of it changed but what the player may change: for a
/// game-folder copy by [`game_folder_changes`] (its settings by extension, XHL-Core's ini naming Kiln's DLL), else by
/// [`player_entries`]. What recovery checks before it takes a published copy for Kiln's or drops a parked one.
fn holds_receipt(path: &Path, receipt: &Placement) -> bool {
    let receipt = current_receipt(path, receipt);
    if receipt.game_folder { game_folder_changes(path, &receipt).is_ok_and(|(_, _, code)| code.is_empty()) }
    else { player_entries(path, receipt.marker.kind, &receipt).ok().flatten().is_some() }
}

/// Code or a manifest in a game-folder copy: the manifest, the Lua, the plugin ini, DLLs. A file of this kind that is
/// new since placement makes the copy the player's (XHL-Core and the package's DLL load what is there).
fn is_game_code(rel: &str) -> bool {
    let low = rel.to_ascii_lowercase();
    let ext = low.rsplit_once('.').map(|(_, x)| x).unwrap_or("");
    low == "mod.json" || low == XHL_PLUGIN_INI || low.starts_with("src/") || matches!(ext, "dll" | "exe" | "asi" | "lua" | "luac")
}

/// A new file that may be the mod's output, never code or a manifest of another mod.
pub(crate) fn is_runtime_output(rel: &str) -> bool {
    !is_game_code(rel) && !rel.to_ascii_lowercase().ends_with(".luau")
        && !MOD_MANIFESTS.iter().any(|m| rel.rsplit('/').next().unwrap_or(rel).eq_ignore_ascii_case(m))
}

/// A file a mod's DLL (or the player) may have written as settings: not the manifest, the Lua, code or the plugin ini.
pub(crate) fn is_game_settings_file(rel: &str) -> bool {
    let low = rel.to_ascii_lowercase();
    !(low == "mod.json" || low == MARKER || low == XHL_PLUGIN_INI || low.starts_with("src/"))
        && crate::settings_files::is_settings_extension(&low)
}

/// XHL-Core's `native-plugin.ini` of a game-folder copy (`dst`), changed since Kiln placed it, is the mod's settings file
/// while its `[Plugin]` entry still names a DLL (a `.dll` file) Kiln placed there, unchanged ([`xhl_ini_dll`]): XHL's plugins keep their
/// settings in it (XHL-Area-Harvest's `[Planting]`, XHL-Free-Climb's `[Climbing]`) and XHL-Core writes its `Enabled`
/// there. One that names another DLL, or none, is code ([`is_game_code`]); so is one the copy did not have.
fn plugin_ini_is_setting(dst: &Path, rel: &str, receipt: &Placement, now: &std::collections::BTreeMap<String, String>) -> bool {
    if !rel.eq_ignore_ascii_case(XHL_PLUGIN_INI) || !receipt.files.contains_key(rel) { return false; }
    plugin_ini_names_placed_dll(&dst.join(rel), receipt, now)
}

/// The XHL-Core ini at `path` names (`Dll=` in `[Plugin]`, [`xhl_ini_dll`]) a `.dll` file `receipt` lists that is
/// unchanged in the copy (`now`, its inventory).
fn plugin_ini_names_placed_dll(path: &Path, receipt: &Placement, now: &std::collections::BTreeMap<String, String>) -> bool {
    let Some(dll) = std::fs::metadata(path).ok().filter(|m| m.len() <= 64 * 1024)
        .and_then(|_| std::fs::read(path).ok()).and_then(|b| xhl_ini_dll(&b)) else { return false };
    receipt.files.iter().any(|(r, hash)| r.eq_ignore_ascii_case(&dll) && r.to_ascii_lowercase().ends_with(".dll") && now.get(r) == Some(hash))
}

/// The DLL the `[Plugin]` section of an XHL-Core `native-plugin.ini` names (`Dll=`, the key and section in any case, as
/// Windows' ini reading has them), relative to the plugin's folder with `/`. UTF-8 (a BOM allowed) or UTF-16LE with
/// its BOM. None: no such entry, or one that leaves the folder (absolute, a drive, `..`).
fn xhl_ini_dll(bytes: &[u8]) -> Option<String> {
    let text = match bytes {
        [0xFF, 0xFE, rest @ ..] => String::from_utf16(&rest.as_chunks::<2>().0.iter().map(|c| u16::from_le_bytes(*c)).collect::<Vec<_>>()).ok()?,
        _ => std::str::from_utf8(bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(bytes)).ok()?.to_string(),
    };
    let mut plugin = false;
    for line in text.lines().map(str::trim) {
        if let Some(section) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
            plugin = section.trim().eq_ignore_ascii_case("Plugin");
        } else if let Some((key, value)) = line.split_once('=').filter(|_| plugin && !line.starts_with([';', '#'])) {
            if !key.trim().eq_ignore_ascii_case("Dll") { continue; }
            let value = value.trim().trim_matches('"').replace('\\', "/");
            let value = value.trim_start_matches("./");
            let leaves = value.is_empty() || value.starts_with('/') || value.contains(':') || value.split('/').any(|p| p == "..");
            return (!leaves).then(|| value.to_string());
        }
    }
    None
}

/// A settings file read for a new copy: its relative path and bytes ([`read_settings`]).
type SettingsFile = (String, Vec<u8>);

/// The settings of an earlier copy (or the stash) that may go into a new copy of `src`, and the ones held back: XHL-Core's
/// `native-plugin.ini` naming a DLL `src` does not have (the new version renamed it), with that DLL. Put into the new
/// copy, it would point XHL-Core at nothing.
fn hold_back_plugin_ini(src: &Path, settings: Vec<SettingsFile>) -> (Vec<SettingsFile>, Vec<(String, String)>) {
    let (mut keep, mut held) = (Vec::new(), Vec::new());
    for (rel, bytes) in settings {
        match xhl_ini_dll(&bytes).filter(|_| rel.eq_ignore_ascii_case(XHL_PLUGIN_INI)) {
            Some(dll) if !has_file_any_case(src, &dll) => held.push((rel, dll)),
            _ => keep.push((rel, bytes)),
        }
    }
    (keep, held)
}

/// `rel` ('/' separated) names a file under `root`, each part in any case (as Windows finds it).
fn has_file_any_case(root: &Path, rel: &str) -> bool {
    let mut at = root.to_path_buf();
    for part in rel.split('/').filter(|p| !p.is_empty()) {
        let Some(next) = std::fs::read_dir(&at).into_iter().flatten().flatten()
            .find(|e| e.file_name().to_str().is_some_and(|n| n.eq_ignore_ascii_case(part))) else { return false };
        at = next.path();
    }
    at != root && at.is_file()
}

fn read_settings(dir: &Path, changed: &[String]) -> Result<Vec<(String, Vec<u8>)>> {
    let mut out = Vec::new();
    for rel in changed.iter().filter(|r| is_game_settings_file(r) || r.eq_ignore_ascii_case(XHL_PLUGIN_INI)) {
        crate::bundle::safe_rel_path(rel)?;
        let p = dir.join(rel);
        refuse_symlink_path(dir, &p)?;
        let meta = std::fs::metadata(&p).map_err(io_at(&p, "reading"))?;
        if meta.len() > 16 * 1024 * 1024 {
            return Err(Error::new(ErrorCode::Refused, format!("{}: changed settings exceed 16 MiB; keeping the mod folder intact", p.display())));
        }
        out.push((rel.clone(), std::fs::read(&p).map_err(io_at(&p, "reading"))?));
    }
    Ok(out)
}

fn stash_dir(game: &Path, kind: ModKind, id: &str) -> PathBuf {
    game.join("kiln/state/placed-settings").join(kind.as_str()).join(id)
}

fn stash_settings(game: &Path, kind: ModKind, id: &str, files: &[(String, Vec<u8>)]) -> Result<()> {
    let dir = stash_dir(game, kind, id);
    refuse_symlink_path(game, &dir)?;
    if files.is_empty() { return Ok(()); }
    let parent = dir.parent().expect("settings stash parent");
    crate::durable::ensure_dir(parent)?;
    let staged = crate::library::TempDir::new(parent, "settings")?;
    let mut entries = Vec::new();
    for (rel, bytes) in files {
        crate::bundle::safe_rel_path(rel)?;
        let to = staged.path().join(rel);
        if let Some(p) = to.parent() { std::fs::create_dir_all(p).map_err(io_at(p, "creating"))?; }
        std::fs::write(&to, bytes).map_err(io_at(&to, "writing"))?;
        entries.push(rel.clone());
    }
    // A failed earlier removal or a player edit may leave older data here. Preserve conflicting values as .kept-N,
    // including file/directory collisions, exactly as generic SET/player-file retention does. Durable before the copy
    // the settings come from is removed.
    keep_entries_durably(game, staged.path(), &dir, &entries.iter().collect::<Vec<_>>())
}

fn stashed_settings(game: &Path, kind: ModKind, id: &str) -> Result<Vec<(String, Vec<u8>)>> {
    let dir = stash_dir(game, kind, id);
    refuse_symlink_path(game, &dir)?;
    if !dir.is_dir() { return Ok(Vec::new()); }
    let files = placement_files(&dir, kind)?;
    read_settings(&dir, &files.into_keys().filter(|r| !r.ends_with('/')
        && !Path::new(r).components().any(|c| is_parked(&c.as_os_str().to_string_lossy()))).collect::<Vec<_>>())
}

fn drop_stash(game: &Path, kind: ModKind, id: &str, restored: &[(String, Vec<u8>)]) -> Result<()> {
    let dir = stash_dir(game, kind, id);
    refuse_symlink_path(game, &dir)?;
    if !dir.is_dir() { return Ok(()); }
    let mut files = Vec::new();
    for (rel, bytes) in restored {
        crate::bundle::safe_rel_path(rel)?;
        let path = dir.join(rel);
        refuse_symlink_path(game, &path)?;
        if path.is_file() && std::fs::read(&path).map_err(io_at(&path, "reading"))? == *bytes {
            files.push(rel.clone());
        }
    }
    // Only values actually restored to the new copy may leave the stash. Earlier .kept-N values, unknown files,
    // and files changed by an external editor remain player-owned, rather than being swept with the directory.
    prune_kept(game, &dir, &files)
}

// ---- servers: each engine's own folder (servers keep the legacy layout, no profiles) ----

/// Where a server's plugin for `kind` reads its mods without a profile (None: not synced to servers).
pub fn server_root(kind: ModKind, server: &Path) -> Option<PathBuf> {
    Some(match kind {
        ModKind::Emf => server.join("emf/mods"),
        ModKind::Eml => server.join("kiln/eml/mods"),
        ModKind::ShroudForge => crate::sfi_routing::route_of(server).sf_mods(server),
        ModKind::Set => server.join(SET_MODS),
        ModKind::Greeneye => server.join("greeneye"),
        // Enshwick's loader reads every folder in <server>/mods (kiln-enshwick hosts it on servers too)
        ModKind::Flame | ModKind::Shroudtopia | ModKind::Enshwick => server.join("mods"),
        // kiln-shroudlink reads shroudlink_mods/*.dll and the DLLs in its direct subfolders (one per synced mod)
        ModKind::Shroudlink => server.join(SHROUDLINK_MODS),
        ModKind::Ember => server.join(EMBER_MODS),
        _ => return None,
    })
}

/// Where the launcher parks a switched-off engine mod on a server (`kiln/disabled/<kind>/<id>`): engines have no
/// common off switch, so the folder leaves the engine's own folder.
pub fn server_disabled_root(kind: ModKind, server: &Path) -> PathBuf {
    server.join("kiln/disabled").join(kind.as_str())
}

/// Is `dir` (in a root several engines share, like `<server>/mods`) a mod of `kind`?
pub fn folder_is(kind: ModKind, dir: &Path) -> bool {
    match kind {
        ModKind::Emf => dir.join("mod.json").is_file(),
        // its roots are Ember's own (ember/mods, kiln/disabled/ember): a folder with one library that no other engine claims
        ModKind::Ember => crate::engines::ember_library(dir).is_some(),
        // <mods>/enshwick/ is Enshwick's loader folder (mods.toml, enshwick.dll), never a mod
        ModKind::Enshwick if dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case(ENSHWICK_LOADER_FOLDER)) => false,
        _ => crate::library::detect(dir).is_ok_and(|d| ModKind::of_detect(d.kind) == Some(kind)),
    }
}

/// An engine folder's identity: (Kiln id, version, name). An Enshwick pack.toml is authoritative; invalid pack
/// metadata has no identity and must never fall through to mod.json or a folder alias.
pub fn identity(dir: &Path) -> (String, Option<String>, Option<String>) {
    let folder = dir.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let pack = is_enshwick_pack(dir);
    let m = if pack {
        let Some(m) = crate::engines::pack_toml(dir) else { return (String::new(), None, None); };
        Some(m)
    } else { read_json(&dir.join("mod.json")) };
    let s = |k: &str| m.as_ref().and_then(|v| v.get(k)).and_then(|x| x.as_str()).map(str::to_owned);
    let explicit = s("id");
    let id = if pack {
        let id = explicit.unwrap_or(folder);
        if !safe_enshwick_id(&id) { return (String::new(), None, None); }
        id
    } else {
        // a manifest id that is not a Kiln id (`HoardersHelper`) gets the slug the Library imports it under, so a
        // server advertises the same id a player's Library holds; no manifest id: the folder name, slugged the same way
        let id = explicit.unwrap_or(folder);
        if crate::manifest::is_mod_id(&id) { id } else { crate::library::id_from_name(&id) }
    };
    (id, s("version"), s("name"))
}

/// What joining players need for an engine mod folder (its mod.json `clients`/`side`, else the kind's default).
pub fn clients_of(kind: ModKind, dir: &Path) -> (Side, Clients) {
    side_of(kind, dir)
}

// ---- settings per format ----

/// A settings screen for one mod: a JSON Schema for the launcher's SchemaForm and the current values.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct EngineSettings {
    pub kind: ModKind,
    pub id: String,
    /// "extended.mod.json" | "shroudtopia.json" | "none"
    pub format: String,
    /// The file the values live in (host path); None when the mod has no settings file yet.
    pub file: Option<String>,
    pub schema: serde_json::Value,
    pub values: serde_json::Value,
    /// Why there is nothing to edit, for the launcher.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub note: Option<String>,
    /// ShroudForge: `file` is in the player's own folder, one Kiln did not place. Kiln writes only a setting the player
    /// changes in the launcher there, and never switches, replaces or removes the folder.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub own_folder: bool,
    /// The file the Settings window's Open button shows (sosmic, 0.2.0-dev.31.25): `file`, when it is there and is the
    /// one the engine reads. Shroudtopia: shroudtopia.json once it exists. ShroudForge: the copy in the game's mods
    /// folder ShroudForge runs (Kiln's or the player's own), never the Library's defaults. None: nothing to open yet.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub open_file: Option<String>,
    /// EML, XHL and ShroudForge mods: their `config.txt` / `config.ini` as the game reads it ([`live_configs`],
    /// 0.2.0-dev.32.3). [`settings`] leaves it empty; the launcher's command fills it from the profile entry.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub configs: Vec<LiveConfig>,
}

/// `<configDir>/shroudtopia/shroudtopia.json`, as kiln-shroudtopia reads it.
pub fn shroudtopia_file(config_dir: &Path) -> PathBuf {
    config_dir.join("shroudtopia").join("shroudtopia.json")
}

/// A JSON Schema from example values (Shroudtopia declares no types: they come from the values).
pub fn schema_from_values(values: &serde_json::Value) -> serde_json::Value {
    use serde_json::{Value, json};
    match values {
        Value::Object(m) => {
            let props: serde_json::Map<String, Value> = m.iter().map(|(k, v)| (k.clone(), schema_from_values(v))).collect();
            json!({ "type": "object", "properties": props })
        }
        Value::Bool(_) => json!({ "type": "boolean" }),
        Value::Number(n) if n.is_i64() || n.is_u64() => json!({ "type": "integer" }),
        Value::Number(_) => json!({ "type": "number" }),
        Value::String(_) => json!({ "type": "string" }),
        Value::Array(_) => json!({ "type": "array" }),
        Value::Null => json!({}),
    }
}

/// The Shroudtopia key of a mod: the profile id, else its mod.json `name` (Shroudtopia's `GetMetaData().name`).
fn shroudtopia_key(doc: &serde_json::Value, id: &str, folder: Option<&Path>) -> String {
    let mods = doc.get("mods").and_then(|m| m.as_object());
    if mods.is_some_and(|m| m.contains_key(id)) {
        return id.to_string();
    }
    let name = folder.and_then(|f| read_json(&f.join("mod.json"))).and_then(|v| v.get("name").and_then(|n| n.as_str()).map(str::to_owned));
    name.unwrap_or_else(|| id.to_string())
}

fn read_json_checked(root: &Path, path: &Path) -> Result<Option<serde_json::Value>> {
    refuse_symlink_path(root, path)?;
    let text = match std::fs::read_to_string(path) {
        Ok(text) => text,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(io_at(path, "reading")(e)),
    };
    crate::jsonc::parse(text.trim_start_matches('\u{feff}')).map(Some)
}

fn validate_setting_id(id: &str) -> Result<()> {
    if !crate::manifest::is_mod_id(id) || id.chars().any(char::is_control) { return Err(Error::invalid("invalid engine mod id")); }
    Ok(())
}

fn validate_value(old: &serde_json::Value, value: &serde_json::Value, key: &str) -> Result<()> {
    use serde_json::Value as V;
    let valid = match (old, value) {
        (V::Object(a), V::Object(b)) => a.keys().eq(b.keys()) && a.iter().all(|(k, v)| validate_value(v, &b[k], k).is_ok()),
        (V::Number(n), V::Number(v)) => !(n.is_i64() || n.is_u64()) || v.is_i64() || v.is_u64(),
        (V::Array(_), V::Array(_)) => true,
        _ => std::mem::discriminant(old) == std::mem::discriminant(value),
    };
    if valid { Ok(()) } else { Err(Error::invalid(format!("{key}: expected the declared setting type"))) }
}

/// The managed root of a profile's config folder: `<data>/profiles/<pid>/config` -> `<data>`, a copied profile's
/// `<game>/kiln/profiles/<pid>/config` -> `<game>/kiln`. Links are refused from there down, so a link inside the data
/// dir or the game's kiln folder above the config folder is refused too. Any other shape is its own root.
fn config_root(config_dir: &Path) -> &Path {
    match config_dir.parent().and_then(Path::parent) {
        Some(c) if c.file_name().is_some_and(|n| n == "profiles") => c.parent().unwrap_or(config_dir),
        _ => config_dir,
    }
}

/// The managed root of a Library entry (`<data>/library/<kind>/<id>/<version>+<hash8>` -> `<data>`); any other shape
/// is its own root.
fn library_root(folder: &Path) -> &Path {
    match folder.ancestors().nth(3) {
        Some(lib) if lib.file_name().is_some_and(|n| n == "library") => lib.parent().unwrap_or(folder),
        _ => folder,
    }
}

/// The settings of one mod of an engine kind. `game_dir` finds ShroudForge's copy, `config_dir` (the profile's config
/// folder) Shroudtopia's file, `folder` is the mod's library folder (defaults for a Shroudtopia mod without values yet).
pub fn settings(kind: ModKind, id: &str, game_dir: Option<&Path>, config_dir: &Path, folder: Option<&Path>) -> Result<EngineSettings> {
    validate_setting_id(id)?;
    if let Some(folder) = folder { refuse_symlink_path(library_root(folder), &folder.join("mod.json"))?; }
    let none = |note: &str| EngineSettings {
        kind, id: id.to_string(), format: "none".into(), file: None,
        schema: serde_json::json!({ "type": "object", "properties": {} }), values: serde_json::json!({}), note: Some(note.into()),
        own_folder: false, open_file: None, configs: Vec::new(),
    };
    match kind {
        ModKind::ShroudForge => {
            // The managed root of the folder: the game folder for the folder ShroudForge reads (Kiln's copy or the
            // player's own), else the data dir of the Library entry.
            let placed = match game_dir.map(|g| sf_folder(g, id, folder, false, &crate::sfi_routing::route_of(g)).map(|f| (g, f))).transpose()? {
                Some((_, SfFolder::Several(dirs))) => return Ok(none(&SfFolder::several(id, &dirs))),
                Some((g, SfFolder::At(p, own))) => Some((g, p, own)),
                _ => None,
            };
            let in_game = placed.is_some();
            let Some((root, dir, own_folder)) = placed.or_else(|| folder.map(|f| (library_root(f), f.to_path_buf(), false))) else {
                return Ok(none("activate the profile once: ShroudForge's settings live in its mods folder"));
            };
            refuse_symlink_path(root, &dir.join("mod.json"))?;
            refuse_symlink_path(root, &dir.join("extended.mod.json"))?;
            let m = crate::shroudforge::read_mod(&dir)?;
            let file = dir.join("extended.mod.json");
            Ok(EngineSettings {
                kind, id: id.to_string(), format: "extended.mod.json".into(),
                file: Some(file.display().to_string()),
                schema: crate::shroudforge::settings_schema(&m), values: crate::shroudforge::settings_values(&m),
                note: (m.settings.is_empty()).then(|| "this mod declares no settings".into()),
                own_folder,
                open_file: (in_game && file.is_file()).then(|| file.display().to_string()),
                configs: Vec::new(),
            })
        }
        ModKind::Shroudtopia => {
            let file = shroudtopia_file(config_dir);
            let doc = read_json_checked(config_root(config_dir), &file)?.unwrap_or_else(|| serde_json::json!({ "mods": {} }));
            if !doc.is_object() || doc.get("mods").is_some_and(|m| !m.is_object()) {
                return Err(Error::invalid("Shroudtopia settings and mods must be objects"));
            }
            let key = shroudtopia_key(&doc, id, folder);
            let mut values = doc.pointer(&format!("/mods/{}", key.replace('~', "~0").replace('/', "~1"))).cloned();
            if values.is_none() {
                // the defaults its manifest declares (kiln-shroudtopia writes them at the first start)
                values = folder.and_then(|f| read_json(&f.join("mod.json"))).and_then(|v| v.pointer("/shroudtopia/default").cloned());
            }
            let values = values.unwrap_or_else(|| serde_json::json!({ "active": true }));
            if !values.is_object() { return Err(Error::invalid("Shroudtopia mod settings must be an object")); }
            Ok(EngineSettings {
                kind, id: key, format: "shroudtopia.json".into(), file: Some(file.display().to_string()),
                schema: schema_from_values(&values), values, note: None, own_folder: false,
                open_file: file.is_file().then(|| file.display().to_string()),
                configs: Vec::new(),
            })
        }
        ModKind::Emf => Ok(none("EMF settings: use the EMF ini editor")),
        ModKind::Enshwick => Ok(none("Enshwick keeps each mod's settings per world (<save>-mod-settings/<id>/settings.toml): use the game's Mods screen or `enshwick config` on the server")),
        ModKind::Ember => Ok(none("Ember mods don't run yet: Ember has not published its mod ABI")),
        _ => Ok(none("this engine's mods declare no settings")),
    }
}

/// Where the settings of a ShroudForge profile entry are in the game ([`sf_folder`]).
enum SfFolder {
    /// The folder, and whether it is the player's own (not a copy Kiln placed).
    At(PathBuf, bool),
    /// More than one folder of the player's holds the entry's package: Kiln does not pick one.
    Several(Vec<PathBuf>),
    Nowhere,
}

impl SfFolder {
    /// The plain sentence for [`SfFolder::Several`].
    fn several(id: &str, dirs: &[PathBuf]) -> String {
        format!("ShroudForge mod {id}: more than one of your folders holds its package ({}). ShroudForge leaves out a package it \
            finds twice, and Kiln does not pick one to change: keep one of them, then change its settings",
            dirs.iter().map(|d| d.display().to_string()).collect::<Vec<_>>().join(", "))
    }
}

/// The ShroudForge package id (mod.json `id`) of the package in `folder`.
fn sf_package_id(folder: &Path) -> Option<String> {
    let file = folder.join("mod.json");
    if std::fs::metadata(&file).ok()?.len() > 1024 * 1024 { return None; }
    read_json(&file)?.get("id")?.as_str().map(str::to_owned)
}

/// The folder ShroudForge reads the settings of the profile entry `id` from in `game`, and whether it is the player's
/// own. Kiln's copy `<mods>/<id>` (its receipt names it; a changed copy is refused when `writing`, as [`owned`] says,
/// and shown as Kiln's when reading). A folder Kiln did not place only when it holds THAT package: its mod.json id is
/// the id of the entry's Library package (`library`, its folder). The player's folder named `<id>` that holds another
/// package is not it; the folders that hold the package are then looked for by id, and more than one is
/// [`SfFolder::Several`]. Without the Library folder a folder Kiln did not place cannot be told, so it is not used.
fn sf_folder(game: &Path, id: &str, library: Option<&Path>, writing: bool, route: &Route) -> Result<SfFolder> {
    let root = route.sf_mods(game);
    let dst = root.join(id);
    if dst.is_dir() {
        let receipts = placements(game)?;
        match owned(game, &receipts, &dst, ModKind::ShroudForge, id) {
            Ok(Some(_)) => return Ok(SfFolder::At(dst, false)),
            Err(e) if writing => return Err(e),
            Err(_) => return Ok(SfFolder::At(dst, false)),
            Ok(None) => {}
        }
    }
    let Some(package) = library.and_then(sf_package_id) else { return Ok(SfFolder::Nowhere) };
    let mut holders: Vec<PathBuf> = std::fs::read_dir(&root).into_iter().flatten().flatten().map(|e| e.path())
        .filter(|p| p.is_dir() && sf_package_id(p).as_deref() == Some(package.as_str())).collect();
    holders.sort();
    Ok(match holders.len() {
        0 => SfFolder::Nowhere,
        1 => SfFolder::At(holders.remove(0), true),
        _ => SfFolder::Several(holders),
    })
}

/// Saves one declared setting with type validation. The command caller refuses writes while the game runs.
/// ShroudForge values live in the owned placed copy; Shroudtopia values live in the effective profile config.
pub fn set_setting(kind: ModKind, id: &str, key: &str, value: &serde_json::Value, game_dir: Option<&Path>, config_dir: &Path,
                   folder: Option<&Path>) -> Result<EngineSettings> {
    validate_setting_id(id)?;
    let _lock = match (kind, game_dir) {
        (ModKind::ShroudForge, Some(game)) => Some(engine_lock(game, &game.join("kiln/state"))?),
        (ModKind::Shroudtopia, _) => Some(engine_lock(config_root(config_dir), config_dir)?),
        _ => None,
    };
    match kind {
        ModKind::ShroudForge => {
            // Kiln's copy, or the player's own folder that serves the entry: the player changing a setting here is the
            // player's own request, so that value (and only it) is written in their folder too. A copy Kiln placed whose
            // library files changed stays refused ([`owned`]); switching, replacing and removing a player's folder
            // stay [`place`]'s refusals.
            let not_there = || Error::not_found(format!("ShroudForge mod {id} is not in ShroudForge's mods folder: activate the profile first"));
            let game = game_dir.ok_or_else(not_there)?;
            let dir = match sf_folder(game, id, folder, true, &crate::sfi_routing::route_of(game))? {
                SfFolder::At(dir, _) => dir,
                SfFolder::Several(dirs) => return Err(Error::new(ErrorCode::Refused, SfFolder::several(id, &dirs))),
                SfFolder::Nowhere => return Err(not_there()),
            };
            refuse_symlink_path(game, &dir.join("mod.json"))?;
            refuse_symlink_path(game, &dir.join("extended.mod.json"))?;
            refuse_symlink_path(game, &dir.join("extended.mod.json.tmp"))?;
            crate::shroudforge::set_setting(&dir, key, value)?;
        }
        ModKind::Shroudtopia => {
            let cur = settings(kind, id, game_dir, config_dir, folder)?;
            let old = cur.values.get(key).ok_or_else(|| Error::invalid(format!("unknown setting {key}")))?;
            validate_value(old, value, key)?;
            let file = shroudtopia_file(config_dir);
            refuse_symlink_path(config_root(config_dir), &crate::util::with_suffix(&file, ".tmp"))?;
            let mut doc = read_json_checked(config_root(config_dir), &file)?.unwrap_or_else(|| serde_json::json!({}));
            if !doc.is_object() || doc.get("mods").is_some_and(|m| !m.is_object()) {
                return Err(Error::invalid("Shroudtopia settings and mods must be objects"));
            }
            let obj = doc.as_object_mut().expect("object");
            let mods = obj.entry("mods").or_insert_with(|| serde_json::json!({}));
            if !mods.is_object() {
                *mods = serde_json::json!({});
            }
            let entry = mods.as_object_mut().expect("object").entry(cur.id.clone()).or_insert_with(|| cur.values.clone());
            if !entry.is_object() {
                *entry = cur.values.clone();
            }
            entry.as_object_mut().expect("object").insert(key.to_string(), value.clone());
            if let Some(p) = file.parent() {
                std::fs::create_dir_all(p).map_err(io_at(p, "creating"))?;
            }
            crate::util::write_json_atomic(&file, &doc)?;
        }
        _ => return Err(Error::new(ErrorCode::Unsupported, format!("{} mods have no settings Kiln can edit", kind.label()))),
    }
    settings(kind, id, game_dir, config_dir, folder)
}

// ---- the config file an EML, XHL or ShroudForge mod runs with (0.2.0-dev.32.3) ----

/// The config files of EML, XHL and ShroudForge mods Kiln shows as the "Live settings file" ([`live_configs`]): files
/// directly in the mod folder, their names in any case. Placement keeps a player's changed file of these names in the
/// game folder (an EML mod's [`settings_files`], any settings file of a game-folder copy, a hand-installed folder that
/// wins over Kiln's copy) and never puts the Library's over it, so the file the game reads can be another than the
/// Library's: HadToRegister's Workshop Speed ran at 2 from a config.txt of 2026-11-13 while the Library's said 20.
pub const CONFIG_FILES: [&str; 2] = ["config.txt", "config.ini"];

/// The kinds whose mods get [`live_configs`].
pub fn has_live_configs(kind: ModKind) -> bool {
    matches!(kind, ModKind::Eml | ModKind::Xhl | ModKind::ShroudForge)
}

/// Whose folder the game reads a mod's config file from ([`LiveConfig::owner`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ConfigOwner {
    /// Kiln's copy in the game folder (its receipt and marker name it).
    Kiln,
    /// A folder in the game the player installed by hand (no receipt of Kiln's names it). It wins over a copy of Kiln's,
    /// and Kiln writes into it only on the player's confirmed request ([`config_default`] with `own_ok`).
    Own,
    /// The Library entry itself: kiln-eml runs a plain EML mod from there. Read-only: it stays as imported, so the
    /// live file is the package's own. (In Copy mode kiln-eml runs the game's copy under `kiln/profiles/` instead, which
    /// keeps a settings file the player changed: that copy is [`ConfigOwner::Kiln`]'s.)
    Library,
}

/// One key whose value differs between the live config file and the package's ([`LiveConfig::changed_keys`]).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ChangedKey {
    /// The `[section]` the key is in, as the package's file (else the live file) spells it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub section: Option<String>,
    pub key: String,
    /// The value in the live file; None: the live file has no such key.
    pub live: Option<String>,
    /// The package's value; None: the package's file has no such key.
    pub default: Option<String>,
}

/// A config file of an EML, XHL or ShroudForge mod as the game reads it, against the package's own ([`live_configs`]).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LiveConfig {
    /// Its name in the mod folder ("config.txt", as the folder spells it).
    pub file: String,
    /// The path the game reads (host path), there or not.
    pub live: String,
    /// The live file is there. Absent: the mod runs with its built-in values (and `differs` when the package ships one).
    pub present: bool,
    /// The package's file in the Library (of the version Kiln's copy is, else the profile's); None: it ships none.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub library: Option<String>,
    /// The live file says something else than the package's: another value, a key more or less ([`config_keys`]: sections,
    /// comments, spacing and order do not count), or for a file that is no `key = value` text, other bytes (line endings
    /// aside). False when the package ships no file to compare with.
    pub differs: bool,
    /// The keys whose values differ, when both files are `key = value` text (`keyed`).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub changed_keys: Vec<ChangedKey>,
    /// Both files read as `key = value` text, so `changed_keys` is the whole difference.
    pub keyed: bool,
    /// The live file's last change (seconds since 1970, UTC).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub mtime: Option<i64>,
    pub owner: ConfigOwner,
    /// The newest copy of the player's file Kiln kept (`<file>.kept-N` in `kiln/kept-mod-files/<kind>/<id>/`), which
    /// [`config_restore`] puts back. None: none kept.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kept: Option<String>,
    /// When that copy was kept (seconds since 1970, UTC).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kept_at: Option<i64>,
}

/// What [`config_default`] or [`config_restore`] did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ConfigChange {
    pub file: String,
    /// The file written (the live one).
    pub live: String,
    /// The live file changed. False: it already held those bytes, nothing was written.
    pub changed: bool,
    /// The name of the copy of the player's file kept before it was written over (`config.txt.kept-1`): what the
    /// launcher's undo hands to [`config_restore`]. None: nothing was kept (the file was not there, or a restore put back
    /// the package's own file).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kept: Option<String>,
    /// The full path of that copy.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kept_path: Option<String>,
    /// The sentence for launcher.log.
    pub note: String,
}

/// Where the game reads the files of a profile entry ([`live_folder`]).
struct LiveFolder {
    dir: PathBuf,
    owner: ConfigOwner,
    /// The managed root links are refused from (the game folder, or the data dir for a Library entry).
    root: PathBuf,
    /// The Library folder the package's own files come from.
    defaults: Option<PathBuf>,
}

/// The folder the game reads the profile entry `m` of `kind` from in `game`, and whose it is. Only the folder the game
/// reads NOW counts: a copy of Kiln's in another folder (left in the other route's folder after a route change, or kept
/// back because its files changed after its own loader went and kiln-eml runs the Library entry) is read by nobody, so
/// it is never the live one. Kiln's copy there (its receipt and marker name it) has the defaults of the Library entry
/// of the copy's own version when the Library has it (a copy Kiln kept back because its files changed is of an older
/// version), else the profile's. By kind:
/// - ShroudForge: the folder ShroudForge reads for the entry on the game's route ([`sf_folder`]): Kiln's copy, or the
///   player's folder that serves the entry (several: none, as [`settings`] says).
/// - An EML mod a native DLL reads in `<game>/mods/` and XHL plugins: Kiln's copy in that folder, else the folder there
///   or the player's own folder of the same mod under another name ([`game_path_of`]), while it is there.
/// - Any other EML mod: while an own loader reads a folder (ShroudForge, Kiln's interpreter, EML's own loader), Kiln's
///   copy there or the player's folder of the same mod there; with none, kiln-eml runs the Library entry, which is then
///   the live file, or in Copy mode the game's copy of it ([`copy_mode_folder`], Kiln's copy: activation keeps one whose
///   only change is its settings file, profile::sync_copies, so the player's values there stay and can be reset).
///
/// None: the game reads no copy of the mod yet (not placed: activation places it).
fn live_folder(dirs: &DataDirs, profile: &crate::profile::Profile, kind: ModKind, m: &crate::profile::ProfileMod, game: &Path)
               -> Result<Option<LiveFolder>> {
    let lib = |version: &str, hash: &str| crate::library::path_of(dirs, &crate::library::LibraryRef {
        kind, id: m.id.clone(), version: version.into(), hash: hash.into() }).ok().filter(|p| p.is_dir());
    let library = lib(&m.version, &m.hash);
    let receipts = placements(game)?;
    let kilns = |dir: &Path| receipts.iter().find(|r| same_folder(&r.path, dir) && r.marker.kind == kind && r.marker.id == m.id)
        .filter(|r| !dir.is_symlink() && dir.is_dir() && marker(dir).as_ref() == Some(&r.marker))
        .map(|r| LiveFolder { dir: dir.to_path_buf(), owner: ConfigOwner::Kiln, root: game.to_path_buf(),
            defaults: lib(&r.marker.version, &r.marker.hash).or_else(|| library.clone()) });
    let at = |dir: PathBuf, owner: ConfigOwner| Some(LiveFolder { dir, owner, root: game.to_path_buf(), defaults: library.clone() });
    let route = crate::sfi_routing::route_of(game);
    Ok(match kind {
        ModKind::ShroudForge => match sf_folder(game, &m.id, library.as_deref(), false, &route)? {
            SfFolder::At(dir, true) => at(dir, ConfigOwner::Own),
            SfFolder::At(dir, false) => kilns(&dir).or_else(|| at(dir, ConfigOwner::Kiln)),
            SfFolder::Several(_) | SfFolder::Nowhere => None,
        },
        ModKind::Eml | ModKind::Xhl if game_folder_of(dirs, kind, m).is_some() => {
            let folder = game_folder_of(dirs, kind, m).expect("checked");
            kilns(&game.join(EML_GAME_MODS).join(folder)).or_else(|| game_path_of(dirs, kind, m, game)
                .filter(|p| !p.is_symlink() && p.is_dir()).and_then(|p| at(p, ConfigOwner::Own)))
        }
        ModKind::Eml => {
            let view = crate::own_loaders::ProfileView::of_profile(profile).with_library(dirs, profile);
            let loaders = crate::own_loaders::find_routed(game, Some(&view), &route);
            let root = crate::own_loaders::of_kind(&loaders, ModKind::Eml)
                .filter(|l| l.delivery == crate::own_loaders::Delivery::Placed).map(|l| l.root(game));
            match (root, &library) {
                // kiln-eml runs the Library entry, or in Copy mode the game's copy of it: a copy Kiln made, whose
                // changed settings file activation keeps as the player's (profile::sync_copies), like a game-folder copy
                (None, Some(dir)) => Some(match copy_mode_folder(game, ModKind::Eml, &m.id) {
                    Some(copy) => LiveFolder { dir: copy, owner: ConfigOwner::Kiln, root: game.to_path_buf(), defaults: Some(dir.clone()) },
                    None => LiveFolder { dir: dir.clone(), owner: ConfigOwner::Library, root: library_root(dir).to_path_buf(), defaults: Some(dir.clone()) },
                }),
                (Some(root), src) => {
                    let dst = root.join(&m.id);
                    if let Some(copy) = kilns(&dst) { return Ok(Some(copy)); }
                    let Some(src) = src else { return Ok(None) };
                    let id = manifest_id_raw(src);
                    let holds = |p: &Path| !p.is_symlink() && p.is_dir() && marker(p).is_none()
                        && id.as_deref().is_some_and(|id| manifest_id_raw(p).is_some_and(|o| o.eq_ignore_ascii_case(id)));
                    if holds(&dst) { at(dst, ConfigOwner::Own) }
                    else { same_mod_elsewhere(&root, kind, src, &dst).and_then(|p| at(p, ConfigOwner::Own)) }
                }
                (None, None) => None,
            }
        }
        _ => None,
    })
}

/// In Copy mode (the game's `kiln/profile.json` says so) the folder under `<game>/kiln/profiles/` the game's profile
/// names for the entry `id` of `kind`, where the plugin reads it instead of the Library entry. None in any other mode, or
/// when the profile names another place.
fn copy_mode_folder(game: &Path, kind: ModKind, id: &str) -> Option<PathBuf> {
    let f = crate::profile::read_game_profile(game).ok().flatten().filter(|f| f.path_mode == Some(crate::game::PathMode::Copy))?;
    let rel = f.mods.folders(kind).into_iter().flatten().find(|x| x.id == id)?.path.trim().to_string();
    if rel.is_empty() || Path::new(&rel).is_absolute() || crate::winpath::is_absolute_game_path(&rel) { return None; }
    let mut dir = game.join(crate::paths::game::KILN);
    for part in rel.split(['\\', '/']).filter(|c| !c.is_empty() && *c != ".") {
        if part == ".." { return None; }
        dir.push(part);
    }
    (dir.starts_with(game.join(crate::paths::game::COPY_PROFILES)) && !dir.is_symlink() && dir.is_dir()).then_some(dir)
}

/// The live config files of the profile entry `id` of `kind` ([`LiveConfig`]), for [`EngineSettings::configs`]: each
/// of [`CONFIG_FILES`] that the live folder ([`live_folder`]) or the package has. Empty for other kinds, without a game
/// folder, or while the game reads no copy of the mod yet. Reads only.
pub fn live_configs(dirs: &DataDirs, profile: &crate::profile::Profile, kind: ModKind, id: &str, game: Option<&Path>) -> Result<Vec<LiveConfig>> {
    let (true, Some(game)) = (has_live_configs(kind), game) else { return Ok(Vec::new()) };
    let Some(m) = profile.mods.list(kind).iter().find(|m| m.id == id) else { return Ok(Vec::new()) };
    let Some(at) = live_folder(dirs, profile, kind, m, game)? else { return Ok(Vec::new()) };
    let mut out = Vec::new();
    for name in CONFIG_FILES {
        let live = file_ignoring_case(&at.dir, name);
        let default = at.defaults.as_deref().and_then(|d| file_ignoring_case(d, name));
        if live.is_none() && default.is_none() { continue; }
        let path = live.clone().unwrap_or_else(|| at.dir.join(default.as_deref().and_then(Path::file_name).map(PathBuf::from).unwrap_or_else(|| name.into())));
        refuse_symlink_path(&at.root, &path)?;
        let live_file = read_config(&path)?;
        let default_file = match (&default, &at.defaults) {
            (Some(f), Some(d)) => { refuse_symlink_path(library_root(d), f)?; read_config(f)? }
            _ => None,
        };
        let (differs, keyed, changed_keys) = file_diff(live_file.as_ref(), &path, default_file.as_ref(), default.as_deref().unwrap_or(&path))?;
        let mtime = std::fs::metadata(&path).and_then(|m| m.modified()).ok().map(crate::util::unix);
        let kept = if at.owner == ConfigOwner::Library { None } else { newest_kept(game, kind, &m.id, &file_name_of(&path))? };
        out.push(LiveConfig {
            file: file_name_of(&path), live: path.display().to_string(), present: live_file.is_some(),
            library: default.map(|p| p.display().to_string()), differs, changed_keys, keyed, mtime, owner: at.owner,
            kept_at: kept.as_ref().and_then(|p| std::fs::metadata(p).and_then(|m| m.modified()).ok()).map(crate::util::unix),
            kept: kept.map(|p| file_name_of(&p)),
        });
    }
    Ok(out)
}

fn file_name_of(path: &Path) -> String {
    path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default()
}

/// The largest config file Kiln reads as text, keeps or writes; a larger one is compared by its bytes alone.
const MAX_CONFIG: u64 = 4 * 1024 * 1024;

/// A config file as [`read_config`] read it.
#[derive(Debug, Clone, PartialEq, Eq)]
enum ConfigFile {
    /// Its bytes (at most [`MAX_CONFIG`]).
    Bytes(Vec<u8>),
    /// Larger than [`MAX_CONFIG`] (its length): never read as text, never kept or written over ([`config_bytes`]).
    Oversize(u64),
}

impl ConfigFile {
    /// The bytes [`config_diff`] gets: none of a file over the limit (only compared with a file that is not there).
    fn bytes(&self) -> &[u8] {
        match self { ConfigFile::Bytes(b) => b, ConfigFile::Oversize(_) => &[] }
    }
}

/// A config file (None: not there): its bytes, or its length when it is over [`MAX_CONFIG`]. At most that much and one
/// byte more is ever read, also of a file that grows meanwhile. Refused: not a regular file (a folder, or a pipe that
/// would never end).
fn read_config(path: &Path) -> Result<Option<ConfigFile>> {
    use std::io::Read;
    match std::fs::metadata(path) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(io_at(path, "reading")(e)),
        Ok(m) if !m.is_file() => return Err(Error::new(ErrorCode::Refused, format!("{}: not a regular file", path.display()))),
        Ok(m) if m.len() > MAX_CONFIG => return Ok(Some(ConfigFile::Oversize(m.len()))),
        Ok(_) => {}
    }
    let mut bytes = Vec::new();
    std::fs::File::open(path).and_then(|f| f.take(MAX_CONFIG + 1).read_to_end(&mut bytes)).map_err(io_at(path, "reading"))?;
    let len = bytes.len() as u64;
    Ok(Some(if len > MAX_CONFIG { ConfigFile::Oversize(len) } else { ConfigFile::Bytes(bytes) }))
}

/// The bytes of a config file Kiln keeps, writes over or writes from ([`read_config`]; None: not there). One over
/// [`MAX_CONFIG`] is refused with nothing changed: Kiln never replaces a file it could not keep whole.
fn config_bytes(path: &Path, what: &str) -> Result<Option<Vec<u8>>> {
    match read_config(path)? {
        None => Ok(None),
        Some(ConfigFile::Bytes(b)) => Ok(Some(b)),
        Some(ConfigFile::Oversize(_)) => Err(Error::new(ErrorCode::Refused, format!(
            "{}: over {} MiB, larger than the config files Kiln {what}; nothing was changed", path.display(), MAX_CONFIG >> 20))),
    }
}

/// (differs, keyed, changed keys) of the live file `live` (read from `live_path`) against the package's `default` (from
/// `default_path`), as [`config_diff`] says. A file over [`MAX_CONFIG`] is compared by its bytes alone: it differs from
/// one of another length, from one of the same length when their SHA-256 differ.
fn file_diff(live: Option<&ConfigFile>, live_path: &Path, default: Option<&ConfigFile>, default_path: &Path) -> Result<(bool, bool, Vec<ChangedKey>)> {
    use ConfigFile::Oversize;
    Ok(match (live, default) {
        (Some(Oversize(a)), Some(Oversize(b))) =>
            (a != b || crate::hash::sha256_file(live_path)?.0 != crate::hash::sha256_file(default_path)?.0, false, Vec::new()),
        (Some(Oversize(_)), Some(_)) | (Some(_), Some(Oversize(_))) => (true, false, Vec::new()),
        (l, d) => config_diff(l.map(ConfigFile::bytes), d.map(ConfigFile::bytes)),
    })
}

/// The text of a config file: UTF-8 (a BOM allowed) or UTF-16LE with its BOM. None: neither.
fn config_text(bytes: &[u8]) -> Option<String> {
    match bytes {
        [0xFF, 0xFE, rest @ ..] => String::from_utf16(&rest.as_chunks::<2>().0.iter().map(|c| u16::from_le_bytes(*c)).collect::<Vec<_>>()).ok(),
        _ => std::str::from_utf8(bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(bytes)).ok().map(str::to_owned),
    }
}

/// The values of a `key = value` config file (INI with `[sections]`, the plain `key=value` lines EML mods and XHL
/// plugins read, `key: value`, or a Lua table `return { key = value, }`): by `section\0key` in lower case (Windows
/// reads INI keys in any case) to (section as written, key as written, value). Blank lines and comments (`;`, `#`, `//`,
/// `--`) do not count, nor does an inline ` ;` or ` --` comment after a value; surrounding quotes and a trailing comma
/// of a value are dropped; a key given twice counts by its last value. None: a line of another shape (the file is no
/// such text).
pub(crate) fn config_keys(bytes: &[u8]) -> Option<std::collections::BTreeMap<String, (Option<String>, String, String)>> {
    let text = config_text(bytes)?;
    let mut out = std::collections::BTreeMap::new();
    let mut section: Option<String> = None;
    for line in text.lines().map(str::trim) {
        if line.is_empty() || [";", "#", "//", "--"].iter().any(|c| line.starts_with(c))
            || matches!(line, "return {" | "return{" | "{" | "}" | "};" | "},") { continue; }
        if let Some(name) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
            section = Some(name.trim().to_string()).filter(|s| !s.is_empty());
            continue;
        }
        let at = line.find('=').or_else(|| line.find(':'))?;
        let key = line[..at].trim();
        if key.is_empty() { return None; }
        let mut value = line[at + 1..].trim();
        for c in [" ;", "\t;", " --", "\t--"] {
            if let Some(i) = value.find(c) { value = value[..i].trim_end(); }
        }
        let value = value.strip_suffix(',').unwrap_or(value).trim();
        let value = [('"', '"'), ('\'', '\'')].iter()
            .find_map(|(a, b)| value.strip_prefix(*a).and_then(|v| v.strip_suffix(*b))).unwrap_or(value);
        let id = format!("{}\0{}", section.as_deref().unwrap_or("").to_lowercase(), key.to_lowercase());
        out.insert(id, (section.clone(), key.to_string(), value.to_string()));
    }
    Some(out)
}

/// (differs, keyed, changed keys) of a live config file against the package's ([`LiveConfig`]).
fn config_diff(live: Option<&[u8]>, default: Option<&[u8]>) -> (bool, bool, Vec<ChangedKey>) {
    let (Some(live), Some(default)) = (live, default) else {
        // no live file: the mod's built-in values, not the package's file; nothing shipped: nothing to compare with
        return (live.is_none() && default.is_some(), false, Vec::new());
    };
    let (Some(a), Some(b)) = (config_keys(live), config_keys(default)) else {
        let plain = |b: &[u8]| config_text(b).map(|t| t.replace("\r\n", "\n").trim_end().to_string());
        let same = match (plain(live), plain(default)) { (Some(x), Some(y)) => x == y, _ => live == default };
        return (!same, false, Vec::new());
    };
    let mut changed = Vec::new();
    for id in a.keys().chain(b.keys().filter(|k| !a.contains_key(*k))) {
        let (l, d) = (a.get(id), b.get(id));
        if l.map(|x| &x.2) == d.map(|x| &x.2) { continue; }
        let (section, key) = d.or(l).map(|x| (x.0.clone(), x.1.clone())).expect("a key of either file");
        changed.push(ChangedKey { section, key, live: l.map(|x| x.2.clone()), default: d.map(|x| x.2.clone()) });
    }
    (!changed.is_empty(), true, changed)
}

/// The copies of the player's `name` kept in `kiln/kept-mod-files/<kind>/<id>/` (`<name>.kept-N`, the name in any
/// case), by N.
fn kept_configs(game: &Path, kind: ModKind, id: &str, name: &str) -> Result<Vec<(u64, PathBuf)>> {
    let dir = kept_dir(game, kind, id);
    refuse_symlink_path(game, &dir)?;
    let mut out: Vec<(u64, PathBuf)> = std::fs::read_dir(&dir).into_iter().flatten().flatten().filter_map(|e| {
        let n = e.file_name().to_str()?.to_string();
        let (base, num) = n.rsplit_once(".kept-")?;
        (base.eq_ignore_ascii_case(name) && !num.is_empty() && num.bytes().all(|b| b.is_ascii_digit()) && e.path().is_file())
            .then(|| num.parse().ok().map(|k| (k, e.path())))?
    }).collect();
    out.sort();
    Ok(out)
}

fn newest_kept(game: &Path, kind: ModKind, id: &str, name: &str) -> Result<Option<PathBuf>> {
    Ok(kept_configs(game, kind, id, name)?.pop().map(|(_, p)| p))
}

/// Keeps `bytes` (the player's `name`) durably as the next `<name>.kept-N` in [`kept_dir`] (one more than the highest
/// there, so the newest has the highest number). Such a file is a recovery copy: placement never carries it into a copy
/// ([`kept_carry`]) and never removes it. Returns its path. Refused, with nothing kept, past the largest number.
fn keep_config(game: &Path, kind: ModKind, id: &str, name: &str, bytes: &[u8]) -> Result<PathBuf> {
    use std::io::Write;
    let full = || Error::new(ErrorCode::Refused, "too many kept copies of this file; nothing was changed");
    let dir = kept_dir(game, kind, id);
    refuse_symlink_path(game, &dir)?;
    let next = match kept_configs(game, kind, id, name)?.last() {
        Some((n, _)) => n.checked_add(1).ok_or_else(full)?,
        None => 1,
    };
    crate::durable::ensure_dir(&dir)?;
    for n in next..=next.saturating_add(999) {
        let path = dir.join(format!("{name}.kept-{n}"));
        refuse_symlink_path(game, &path)?;
        let mut f = match std::fs::OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(f) => f,
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(io_at(&path, "keeping")(e)),
        };
        f.write_all(bytes).and_then(|_| f.sync_all()).map_err(io_at(&path, "keeping"))?;
        crate::durable::flush_dir(&dir)?;
        return Ok(path);
    }
    Err(full())
}

/// The name of a config file the launcher asks about, as [`CONFIG_FILES`] spells it.
fn config_name(file: &str) -> Result<&'static str> {
    CONFIG_FILES.iter().copied().find(|n| n.eq_ignore_ascii_case(file))
        .ok_or_else(|| Error::invalid(format!("{file}: Kiln resets only {}", CONFIG_FILES.join(" and "))))
}

/// The profile entry, the live folder and the live file of a config change, under the engine lock with the game
/// closed. `own_ok`: the player confirmed writing into a folder they installed by hand.
struct ConfigTarget {
    m: crate::profile::ProfileMod,
    at: LiveFolder,
    live: PathBuf,
    _lock: std::fs::File,
}

fn config_target(dirs: &DataDirs, profile: &crate::profile::Profile, kind: ModKind, id: &str, game: &Path, name: &str, own_ok: bool,
                 running: &dyn Fn() -> Result<bool>) -> Result<ConfigTarget> {
    validate_setting_id(id)?;
    if !has_live_configs(kind) {
        return Err(Error::new(ErrorCode::Unsupported, format!("{} mods have no config file Kiln resets", kind.label())));
    }
    let m = profile.mods.list(kind).iter().find(|m| m.id == id).cloned()
        .ok_or_else(|| Error::not_found(format!("{} mod {id} is not in profile {}", kind.as_str(), profile.id)))?;
    let lock = engine_lock(game, &game.join("kiln/state"))?;
    if running()? {
        return Err(Error::new(ErrorCode::GameRunning, "Close the game first: it reads this file while it runs."));
    }
    let at = live_folder(dirs, profile, kind, &m, game)?.ok_or_else(|| Error::not_found(format!(
        "{} mod {id} is not in the game folder yet: activate the profile first", kind.label())))?;
    match at.owner {
        ConfigOwner::Library => return Err(Error::new(ErrorCode::Refused, format!(
            "{id} runs from its Library entry, which stays as imported: its {name} is the package's own"))),
        ConfigOwner::Own if !own_ok => return Err(Error::new(ErrorCode::Conflict, format!(
            "{} was installed by hand, not placed by Kiln: confirm to replace its {name}", at.dir.display()))),
        _ => {}
    }
    let live = file_ignoring_case(&at.dir, name).unwrap_or_else(|| at.dir.join(name));
    refuse_symlink_path(game, &at.dir)?;
    refuse_symlink_path(game, &live)?;
    Ok(ConfigTarget { m, at, live, _lock: lock })
}

/// "Use the package's default": puts the package's `file` (config.txt or config.ini, from the Library entry the live
/// folder's defaults come from, [`live_folder`]) over the one the game reads, after keeping the player's as the next
/// `<file>.kept-N` in `kiln/kept-mod-files/<kind>/<id>/` ([`keep_config`]; [`config_restore`] puts it back). Under the
/// engine lock; `running` is asked under it, and a running game is `game_running`. Refuses: `unsupported` for another
/// kind, `invalid_argument` for another file name, `not_found` (no such profile entry, no copy in the game yet, a package
/// without that file), `refused` for a mod kiln-eml runs from its Library entry (the live file is the package's), for
/// a link on the way and for a live or package file over [`MAX_CONFIG`] (Kiln never replaces a file it could not keep
/// whole), `conflict` for a folder the player installed by hand unless `own_ok` (the launcher asks first).
/// The next start reads the new values; ShroudForge's startup pass runs again once (its input changed).
#[allow(clippy::too_many_arguments)]
pub fn config_default(dirs: &DataDirs, profile: &crate::profile::Profile, kind: ModKind, id: &str, game: &Path, file: &str, own_ok: bool,
                      running: &dyn Fn() -> Result<bool>) -> Result<ConfigChange> {
    let name = config_name(file)?;
    let t = config_target(dirs, profile, kind, id, game, name, own_ok, running)?;
    let defaults = t.at.defaults.as_deref().ok_or_else(|| Error::not_found(format!("the Library has no package for {id}")))?;
    let default = file_ignoring_case(defaults, name).ok_or_else(|| Error::not_found(format!("{id}'s package ships no {name}")))?;
    refuse_symlink_path(library_root(defaults), &default)?;
    let bytes = config_bytes(&default, "puts in place")?.ok_or_else(|| Error::not_found(format!("{id}'s package ships no {name}")))?;
    let live_name = file_name_of(&t.live);
    // the player's file whole, or refused before anything is kept or written
    let before = config_bytes(&t.live, "keeps")?;
    let show = t.live.display().to_string();
    if before.as_deref() == Some(bytes.as_slice()) {
        return Ok(ConfigChange { file: live_name, live: show.clone(), changed: false, kept: None, kept_path: None,
            note: format!("{}:{id}: {show} already is the package's {name}", kind.as_str()) });
    }
    let kept = before.map(|b| keep_config(game, kind, &t.m.id, &live_name, &b)).transpose()?;
    crate::util::write_atomic_exclusive(&t.live, &bytes)?;
    let note = format!("{}:{id}: {show} now holds the package's {name} ({}){}", kind.as_str(), default.display(),
        kept.as_ref().map(|k| format!("; the earlier file is kept as {}", k.display())).unwrap_or_default());
    Ok(ConfigChange { file: live_name, live: show, changed: true, kept: kept.as_deref().map(file_name_of),
        kept_path: kept.map(|k| k.display().to_string()), note })
}

/// Undo of [`config_default`]: puts the kept copy `kept` (`<file>.kept-N` in `kiln/kept-mod-files/<kind>/<id>/`, as
/// [`LiveConfig::kept`] or [`ConfigChange::kept`] names it) back as the live `file`, and removes it from there. What the
/// live file holds then is kept too (a next `.kept-N`) unless it is the package's own file or already those bytes, so
/// no value of the player's is lost. Same lock, game check and refusals as [`config_default`]; a folder the player
/// installed by hand needs no second confirmation (these are their own bytes going back). `not_found`: no such copy;
/// `refused` also for a kept copy or live file over [`MAX_CONFIG`], with nothing changed.
#[allow(clippy::too_many_arguments)]
pub fn config_restore(dirs: &DataDirs, profile: &crate::profile::Profile, kind: ModKind, id: &str, game: &Path, file: &str, kept: &str,
                      running: &dyn Fn() -> Result<bool>) -> Result<ConfigChange> {
    let name = config_name(file)?;
    let numbered = kept.rsplit_once(".kept-").is_some_and(|(base, n)| base.eq_ignore_ascii_case(name) && !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()));
    if !numbered || kept.contains(['/', '\\']) {
        return Err(Error::invalid(format!("{kept}: not a kept copy of {name}")));
    }
    let t = config_target(dirs, profile, kind, id, game, name, true, running)?;
    let dir = kept_dir(game, kind, &t.m.id);
    let from = dir.join(kept);
    refuse_symlink_path(game, &from)?;
    let bytes = config_bytes(&from, "puts back")?.filter(|_| from.is_file()).ok_or_else(|| Error::not_found(format!("{}: no such kept copy", from.display())))?;
    let live_name = file_name_of(&t.live);
    // the file it replaces whole, or refused before anything is kept or written
    let before = config_bytes(&t.live, "keeps")?;
    // (the package's file only spares keeping a copy of it: one Kiln cannot read whole is never taken as it)
    let package = match t.at.defaults.as_deref().and_then(|d| file_ignoring_case(d, name).map(|f| (d, f))) {
        Some((d, f)) => {
            refuse_symlink_path(library_root(d), &f)?;
            match read_config(&f)? { Some(ConfigFile::Bytes(b)) => Some(b), _ => None }
        }
        None => None,
    };
    let parked = match &before {
        Some(b) if *b != bytes && Some(b) != package.as_ref() => Some(keep_config(game, kind, &t.m.id, &live_name, b)?),
        _ => None,
    };
    if before.as_deref() != Some(bytes.as_slice()) { crate::util::write_atomic_exclusive(&t.live, &bytes)?; }
    prune_kept(game, &dir, &[kept.to_string()])?;
    let show = t.live.display().to_string();
    let note = format!("{}:{id}: {show} holds your earlier {name} again (from {}){}", kind.as_str(), from.display(),
        parked.as_ref().map(|p| format!("; what it held is kept as {}", p.display())).unwrap_or_default());
    Ok(ConfigChange { file: live_name, live: show, changed: before.as_deref() != Some(bytes.as_slice()),
        kept: parked.as_deref().map(file_name_of), kept_path: parked.map(|p| p.display().to_string()), note })
}

// ---- XHL-Core under its own name ----

/// Where Kiln chain-loads XHL-Core from when its Library file is called `dinput8.dll`:
/// `<game>/kiln/chain/<library id>/` ([`xhl_core_chain_dlls`]).
pub const XHL_CORE_COPIES: &str = crate::paths::game::CHAIN_DIR;
/// XHL-Core's DLL in that copy.
pub const XHL_CORE_DLL: &str = "xhl-core.dll";
/// The log XHL-Core writes next to its DLL (the support report reads it: report::xhl_core_logs).
pub(crate) const XHL_CORE_LOG: &str = "XHL-Native-Plugin-Host.log";

/// The DLLs of the dllmain native mod in the Library folder `folder` as Kiln chain-loads them, `(Library file, file in
/// the copy)`, when one of them is XHL-Core named `dinput8.dll` (known by its bytes, so an entry imported before Kiln
/// knew XHL-Core 2.x counts too). None for every other mod, which runs from its Library entry (Auto Loot Plus's
/// `dinput8.dll` too).
///
/// XHL-Core 2.x picks its role in DllMain: when `GetModuleHandleW(L"dinput8.dll")` is its own module it takes the
/// role "primary" and starts its plugins when the game calls its own DirectInput8Create. Behind Kiln's proxy the game's
/// import is bound to the proxy, which forwards to the system's dinput8.dll, so that call never comes. Under Wine the
/// lookup answers with the DLL Kiln just loaded when that is called `dinput8.dll` (a player's log: "role=primary." and
/// no plugin started). Under another name XHL-Core finds the game's import bound to another module, wraps it and
/// starts its plugins at the game's first DirectInput8Create call ("role=chained"). So Kiln chain-loads a copy named
/// [`XHL_CORE_DLL`] from [`xhl_core_copy`]: profile::render names that folder, compat::dllmain_entries the DLL in it,
/// and [`place`] makes it.
pub fn xhl_core_chain_dlls(folder: &Path) -> Option<Vec<(String, String)>> {
    let n = crate::manifest::read_native(folder).ok()?;
    if n.phase != crate::manifest::NativePhase::Dllmain { return None; }
    let named = |dir: &Path, name: &str| std::fs::read_dir(dir).into_iter().flatten().flatten()
        .any(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case(name));
    let mut renamed = false;
    let mut dlls = Vec::new();
    for d in &n.dlls {
        let (dir, file) = d.rsplit_once('/').unwrap_or(("", d));
        let path = folder.join(d);
        let xhl = file.eq_ignore_ascii_case("dinput8.dll")
            && std::fs::metadata(&path).is_ok_and(|m| m.is_file() && m.len() <= 128 * 1024 * 1024)
            && std::fs::read(&path).is_ok_and(|b| crate::library::is_xhl_core(&b));
        if !xhl {
            dlls.push((d.clone(), d.clone()));
            continue;
        }
        // a package that has a file of that name next to it already stays as it is
        if named(&folder.join(dir), XHL_CORE_DLL) { return None; }
        renamed = true;
        dlls.push((d.clone(), if dir.is_empty() { XHL_CORE_DLL.to_string() } else { format!("{dir}/{XHL_CORE_DLL}") }));
    }
    renamed.then_some(dlls)
}

/// Kiln's copy of a native mod [`xhl_core_chain_dlls`] renames: `<game>/kiln/chain/<library id>` (joined per component,
/// so a Windows path has one kind of separator).
pub fn xhl_core_copy(game: &Path, id: &str) -> PathBuf {
    XHL_CORE_COPIES.split('/').fold(game.to_path_buf(), |p, c| p.join(c)).join(id)
}

/// [`xhl_core_copy`] relative to `<game>/kiln/`, as Copy mode names it in profile.json (and chain.ini after it).
pub fn xhl_core_copy_rel(id: &str) -> String {
    format!("{}/{id}", XHL_CORE_COPIES.trim_start_matches("kiln/"))
}

fn is_xhl_core_copy(game: &Path, r: &Placement) -> bool {
    r.marker.kind == ModKind::Native && !r.game_folder && same_parent(&r.path, &xhl_core_copy(game, "id"))
}

/// The files of XHL-Core's copy, `(file in the copy, bytes)`: the Library entry's files, the renamed DLLs under their
/// new names, and native.json naming them so (the rest of it as it was). Left out is what XHL-Core writes or reads next
/// to itself: its log, and a `mods` folder (it would load its plugins from there instead of the game's mods folder,
/// where Kiln places the XHL mods and the package's settings folders). Refused when the entry is not as imported
/// (`hash`), apart from that log: XHL-Core wrote it into the entry when it ran from there.
fn xhl_core_copy_files(folder: &Path, hash: &str, dlls: &[(String, String)]) -> Result<Vec<(String, Vec<u8>)>> {
    let lower = |s: &str| s.to_ascii_lowercase();
    let renamed: Vec<(String, &str)> = dlls.iter().filter(|(l, r)| l != r).map(|(l, r)| (lower(l), r.as_str())).collect();
    let next_to: Vec<String> = renamed.iter().map(|(l, _)| l.rsplit_once('/').map_or(String::new(), |(d, _)| format!("{d}/"))).collect();
    let is_log = |p: &str| next_to.iter().any(|d| lower(p) == format!("{d}{}", lower(XHL_CORE_LOG)));
    let in_mods = |p: &str| next_to.iter().any(|d| lower(p).starts_with(&format!("{d}mods/")));
    let records = crate::hash::dir_records(folder)?;
    if crate::hash::dirhash_records(records.clone())? != hash
        && crate::hash::dirhash_records(records.iter().filter(|r| !is_log(&r.path)).cloned())? != hash
    {
        return Err(Error::new(ErrorCode::HashMismatch, format!("{}: the Library entry changed since it was imported", folder.display())));
    }
    let mut out = Vec::new();
    for r in records.iter().filter(|r| !is_log(&r.path) && !in_mods(&r.path) && r.path != crate::manifest::NATIVE_MANIFEST) {
        let from = folder.join(&r.path);
        let bytes = std::fs::read(&from).map_err(io_at(&from, "reading"))?;
        if crate::hash::sha256_hex(&bytes) != r.sha256 {
            return Err(Error::new(ErrorCode::HashMismatch, format!("{}: changed while copying", from.display())));
        }
        let rel = renamed.iter().find(|(l, _)| *l == lower(&r.path)).map_or_else(|| r.path.clone(), |(_, run)| run.to_string());
        out.push((rel, bytes));
    }
    let manifest = folder.join(crate::manifest::NATIVE_MANIFEST);
    let mut doc = crate::jsonc::parse(&std::fs::read_to_string(&manifest).map_err(io_at(&manifest, "reading"))?)?;
    doc["dlls"] = serde_json::Value::from(dlls.iter().map(|(_, run)| run.clone()).collect::<Vec<_>>());
    let mut text = serde_json::to_string_pretty(&doc)?;
    text.push('\n');
    out.push((crate::manifest::NATIVE_MANIFEST.to_string(), text.into_bytes()));
    Ok(out)
}

/// sha256 of a regular file; None when there is none.
fn file_sha(path: &Path) -> Result<Option<String>> {
    match std::fs::symlink_metadata(path) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(io_at(path, "inspecting")(e)),
        Ok(m) if m.is_file() => Ok(Some(crate::hash::sha256_file(path)?.0)),
        Ok(_) => Err(Error::new(ErrorCode::Refused, format!("{}: not a regular file", path.display()))),
    }
}

/// Places one copy for [`place_xhl_core_copies`]: true when it wrote, false when it was current. Ownership goes file by
/// file: Kiln writes a file of the copy only where there is none or where the file still holds the bytes its receipt
/// lists, and leaves every other file there as it is (XHL-Core's log). A file of the copy that holds other bytes
/// (changed since Kiln wrote it, or put there by hand) is refused, and the copy is left as it is.
fn place_xhl_core_copy(dirs: &DataDirs, game: &Path, src: &Path, dlls: &[(String, String)], dst: &Path, want: Marker,
                       receipts: &mut Vec<Placement>) -> Result<bool> {
    refuse_symlink_path(&dirs.root, src)?;
    refuse_symlink_path(game, dst)?;
    let files = xhl_core_copy_files(src, &want.hash, dlls)?;
    let listed: std::collections::BTreeMap<String, String> = files.iter().map(|(rel, b)| (rel.clone(), crate::hash::sha256_hex(b))).collect();
    let earlier = receipts.iter().find(|r| same_folder(&r.path, &dst) && is_xhl_core_copy(game, r)).cloned();
    let ours = |rel: &str, have: &str| earlier.as_ref().and_then(|r| r.files.get(rel)).is_some_and(|h| h == have);
    let mut write = Vec::new();
    for (rel, bytes) in &files {
        let path = dst.join(rel);
        refuse_symlink_path(game, &path)?;
        match file_sha(&path)? {
            None => write.push((path, bytes)),
            Some(have) if have == listed[rel] => {}
            Some(have) if ours(rel, &have) => write.push((path, bytes)),
            Some(_) => return Err(Error::new(ErrorCode::Refused, format!(
                "{}: not the file Kiln placed (changed since, or put there by hand); Kiln leaves the copy as it is", path.display()))),
        }
    }
    // files of an earlier version's copy this one does not have: Kiln's own (unchanged) go
    let mut gone = Vec::new();
    for (rel, sha) in earlier.iter().flat_map(|r| r.files.iter()).filter(|(rel, _)| !listed.contains_key(*rel)) {
        crate::bundle::safe_rel_path(rel)?;
        let path = dst.join(rel);
        refuse_symlink_path(game, &path)?;
        if file_sha(&path)?.as_ref() == Some(sha) { gone.push(path); }
    }
    if write.is_empty() && gone.is_empty() && earlier.as_ref().is_some_and(|r| r.marker == want && r.files == listed) {
        return Ok(false);
    }
    for (path, bytes) in &write {
        crate::util::write_atomic_exclusive(path, bytes)?;
    }
    for path in &gone {
        std::fs::remove_file(path).map_err(io_at(path, "removing"))?;
    }
    put_placement(game, receipts, &Placement { path: dst.to_path_buf(), marker: want, files: listed, extension: None, game_folder: false })?;
    Ok(true)
}

/// Removes an XHL-Core copy Kiln placed: its files that still hold the bytes of Kiln's receipt, then the receipt.
/// Returns the files that changed since: then nothing is removed and the receipt stays. Folders left empty go; anything
/// else in the copy (XHL-Core's log) stays where it is.
fn remove_xhl_core_copy(game: &Path, receipts: &mut Vec<Placement>, r: &Placement) -> Result<Vec<String>> {
    let mut remove = Vec::new();
    let mut changed = Vec::new();
    for (rel, sha) in &r.files {
        crate::bundle::safe_rel_path(rel)?;
        let path = r.path.join(rel);
        refuse_symlink_path(game, &path)?;
        match file_sha(&path) {
            Ok(None) => {}
            Ok(Some(have)) if have == *sha => remove.push(path),
            _ => changed.push(rel.clone()),
        }
    }
    if !changed.is_empty() { return Ok(changed); }
    for path in &remove {
        std::fs::remove_file(path).map_err(io_at(path, "removing"))?;
    }
    let next: Vec<Placement> = receipts.iter().filter(|x| !same_folder(&x.path, &r.path)).cloned().collect();
    save_placements(game, &next)?;
    *receipts = next;
    let mut folders: Vec<&Path> = remove.iter().flat_map(|p| p.ancestors().skip(1)).filter(|d| d.starts_with(&r.path)).collect();
    folders.sort_by(|a, b| b.components().count().cmp(&a.components().count()).then_with(|| a.cmp(b)));
    folders.dedup();
    for d in folders {
        let _ = std::fs::remove_dir(d);
    }
    Ok(Vec::new())
}

/// Why an XHL-Core copy stays (its files `changed` since Kiln placed them). Nothing loads it while chain.ini does not
/// name it.
fn xhl_core_kept(path: &Path, changed: &[String]) -> RetainedPlacement {
    RetainedPlacement { path: path.to_path_buf(), may_run: false, off: false, reason: format!(
        "files of Kiln's XHL-Core copy were changed since Kiln placed them ({}); Kiln neither updates nor removes it", some_names(changed)) }
}

/// The copies [`xhl_core_chain_dlls`] asks for, for every enabled native mod of `profile`. `prune` (activation):
/// Kiln's copies the profile does not want go, and one that cannot be placed or removed is reported, never an error.
/// Without it (play-once) nothing is removed, an error stops the start, and the copy of another version of the mod that
/// the active profile runs is not replaced.
fn place_xhl_core_copies(dirs: &DataDirs, profile: &crate::profile::Profile, game: &Path, receipts: &mut Vec<Placement>,
                         rep: &mut PlaceReport, prune: bool) -> Result<()> {
    let active = if prune { None } else { crate::profile::read_game_profile(game)? };
    let runs_active = |have: &Marker| active.iter().flat_map(|f| &f.mods.native).any(|f| f.enabled && f.id == have.id
        && f.version.as_deref() == Some(have.version.as_str()) && f.hash.as_deref() == Some(have.hash.as_str()));
    let mut wanted = Vec::new();
    for (m, src, dlls) in xhl_core_mods(dirs, profile) {
        let tag = format!("native:{}", m.id);
        let dst = xhl_core_copy(game, &m.id);
        wanted.push(dst.clone());
        let want = Marker { format: 1, kind: ModKind::Native, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
        if !prune && marker_at(receipts, &dst).is_some_and(|have| *have != want && runs_active(have)) {
            return Err(Error::new(ErrorCode::Unsupported, format!("{tag}: XHL-Core runs from Kiln's copy in {}, which holds the active \
                profile's version; activate this profile to change it before playing (play-once keeps the active selection)", dst.display())));
        }
        match place_xhl_core_copy(dirs, game, &src, &dlls, &dst, want, receipts) {
            Ok(true) => rep.placed.push(tag),
            Ok(false) => rep.kept.push(tag),
            Err(e) if !prune => return Err(e),
            Err(e) => rep.warnings.push(format!("{tag}: Kiln's copy of XHL-Core in {} was not written ({}); the game loads what \
                is there now, if anything", dst.display(), reason_at(&dst, e.message))),
        }
    }
    if !prune { return Ok(()); }
    let stale: Vec<Placement> = receipts.iter().filter(|r| is_xhl_core_copy(game, r) && !wanted.iter().any(|path| same_folder(path, &r.path))).cloned().collect();
    for r in stale {
        let tag = format!("native:{}", r.marker.id);
        match remove_xhl_core_copy(game, receipts, &r) {
            Ok(changed) if changed.is_empty() => rep.removed.push(tag),
            Ok(changed) => { rep.changed.push(tag); rep.retained.push(xhl_core_kept(&r.path, &changed)); }
            Err(e) => {
                rep.changed.push(tag);
                rep.retained.push(RetainedPlacement { path: r.path.clone(), reason: reason_at(&r.path, e.message), may_run: false, off: false });
            }
        }
    }
    Ok(())
}

/// An enabled native mod that runs from an XHL-Core copy: (entry, Library folder, its DLLs as [`xhl_core_chain_dlls`]
/// names them).
type XhlCoreMod<'a> = (&'a crate::profile::ProfileMod, PathBuf, Vec<(String, String)>);

/// The enabled native mods of `profile` that run from an XHL-Core copy.
fn xhl_core_mods<'a>(dirs: &DataDirs, profile: &'a crate::profile::Profile) -> Vec<XhlCoreMod<'a>> {
    profile.mods.native.iter().filter(|m| m.enabled).filter_map(|m| {
        let r = crate::library::LibraryRef { kind: ModKind::Native, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() };
        let src = crate::library::path_of(dirs, &r).ok()?;
        let dlls = xhl_core_chain_dlls(&src)?;
        Some((m, src, dlls))
    }).collect()
}

/// Play-once: the XHL-Core copies the profile of one start runs from ([`place_xhl_core_copies`] without removing any).
/// Nothing is written when the profile has none.
pub fn place_xhl_core_for_once(dirs: &DataDirs, profile: &crate::profile::Profile, game: &Path) -> Result<()> {
    place_xhl_core_for_once_routed(dirs, profile, game, &crate::sfi_routing::route_of(game))
}

/// [`place_xhl_core_for_once`] on the route the play-once start decided once ([`crate::sfi_routing`]): the receipts it
/// saves are spelled by that route ([`RouteScope`]), never by one decided again from kiln.json meanwhile.
pub fn place_xhl_core_for_once_routed(dirs: &DataDirs, profile: &crate::profile::Profile, game: &Path, route: &Route) -> Result<()> {
    let _scope = RouteScope::enter(route);
    if xhl_core_mods(dirs, profile).is_empty() { return Ok(()); }
    let _lock = engine_lock(game, &game.join("kiln/state"))?;
    let mut receipts = placements(game)?;
    place_xhl_core_copies(dirs, profile, game, &mut receipts, &mut PlaceReport::default(), false)
}

// ---- status ----

/// A filesystem prerequisite, not evidence that the host or a mod ran successfully.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct HostPrerequisite {
    pub available: bool,
    pub text: String,
}

/// Recognize XHL-Core only on configured load paths, never from a plugin DLL or a generic chain-loader marker.
/// On Unix only Wine's Z: absolute mapping is reversible here; unknown drive mappings remain unverified.
pub fn xhl_host(game_dir: &Path) -> HostPrerequisite {
    let mut paths: Vec<PathBuf> = crate::engines::scan_proxies(game_dir).into_iter()
        .map(|p| game_dir.join(p.name)).collect();
    if let Ok(ini) = crate::chain::read(game_dir) {
        for e in ini.chain.iter().chain(&ini.profile).chain(&ini.late)
            .filter(|e| e.status == crate::chain::EntryStatus::Ok)
        {
            let rel = e.path.replace('\\', "/");
            let path = if e.relative {
                if Path::new(&rel).components().any(|c| !matches!(c, std::path::Component::Normal(_))) { continue; }
                game_dir.join("kiln").join(rel)
            } else if cfg!(windows) { PathBuf::from(&e.path) }
            else if rel.get(..3).is_some_and(|p| p.eq_ignore_ascii_case("z:/")) {
                PathBuf::from(&rel[2..])
            } else { continue; };
            paths.push(path);
        }
    }
    let available = paths.into_iter().any(|p| {
        let Ok(m) = std::fs::symlink_metadata(&p) else { return false };
        if !m.is_file() || m.len() > 128 * 1024 * 1024 { return false; }
        let Ok(b) = std::fs::read(&p) else { return false };
        crate::pe::is_pe64_dll(&b) && crate::pe::parse(&b).is_ok_and(|p| p.exports.iter().any(|s| s == "DirectInput8Create"))
            && ["XHL-Native-Plugin-Host.log", "native-plugin.ini"].iter().all(|s| crate::pe::contains_text(&b, s))
    });
    HostPrerequisite { available, text: if available {
        "XHL-Core is recognized on an active proxy/chain path. Only that external host loads XHL companions; placement does not verify gameplay. On Wine/Proton, proxy loading also needs its DLL override."
    } else {
        "Requires XHL-Core: no recognized host was found on this game's active proxy/chain paths. Import XHL-Core separately as a Native mod and enable it, or install it using its author's instructions. Kiln never loads companion plugin DLLs itself; unknown Wine drive mappings cannot be verified here."
    }.into() }
}

/// One engine plugin's state file, or an external host's prerequisite report.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct EngineStatus {
    pub kind: ModKind,
    pub plugin: String,
    /// `kiln/state/<engine>.json` as written by the plugin (None: the plugin has not run in this game yet).
    pub state: Option<serde_json::Value>,
    /// A present but unreadable or malformed state file must not look like a plugin that never ran.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub error: Option<String>,
    /// The file's host path.
    pub file: String,
    /// This engine's own loader, when one is installed in the game, and what it means for the active profile's mods
    /// of the kind (`text`: one sentence for the launcher). None: no own loader of this engine is installed.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub own_loader: Option<crate::own_loaders::OwnLoaderNote>,
    /// SF's own runtime heartbeat, per-mod observations and errors (not implied by the adapter being hosted).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub effects: Option<crate::shroudforge::SfEffects>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub prerequisite: Option<HostPrerequisite>,
    /// ShroudForge's startup pass failed at the last start ([`crate::sf_startup::EngineNotes`]): on the `shroudforge`
    /// row whoever ran it, on the `eml` row as a pointer while ShroudForge runs the EML mods.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub startup_failed: Option<crate::sf_startup::SfStartupNote>,
    /// ShroudForge's startup pass failed in one mod and ran again without it ([`crate::sf_startup::skipped`]): on the
    /// `shroudforge` row, a warning (the other mods of the pass loaded).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub startup_skipped: Option<crate::sf_startup::SfSkipNote>,
}

/// The state file name of a kind's plugin.
pub fn state_file(kind: ModKind) -> Option<&'static str> {
    Some(match kind {
        ModKind::Emf => "emf.json",
        ModKind::Eml => "eml.json",
        ModKind::ShroudForge => "shroudforge.json",
        ModKind::Greeneye => "greeneye.json",
        ModKind::Flame => "flame.json",
        ModKind::Shroudtopia => "shroudtopia.json",
        ModKind::Set => "set.json",
        ModKind::Enshwick => "enshwick.json",
        ModKind::Shroudlink => "shroudlink.json",
        ModKind::Ember => "ember.json",
        ModKind::Dllmod => "dllmod.json",
        _ => return None,
    })
}

/// Every engine plugin's state in `<game>/kiln/state/` (EMF, EML, ShroudForge, Greeneye, Flame, Shroudtopia, SET,
/// Enshwick, shroudlink, Ember).
pub fn status(game_dir: &Path) -> Vec<EngineStatus> {
    let view = crate::profile::read_game_profile(game_dir).ok().flatten().map(|f| crate::own_loaders::ProfileView::of_file(&f).with_file_sources(&f, game_dir));
    let loaders = crate::own_loaders::find(game_dir, view.as_ref());
    let notes = crate::own_loaders::notes(game_dir, &loaders, view.as_ref());
    // in kiln mode ShroudForge's own record of its startup pass (below <game>/shroudforge, with
    // kiln-shroudforge's word) belongs to a hosted start: it is not read, and no row carries it (the ShroudForge row is
    // kiln-sfi's sfi.json, crate::sfi_state)
    let sf_startup = if crate::sfi_routing::route_of(game_dir).interpreter() {
        crate::sf_startup::EngineNotes::default()
    } else {
        crate::sf_startup::EngineNotes::read(game_dir, &loaders)
    };
    ModKind::ALL
        .into_iter()
        .filter_map(|k| {
            if k == ModKind::Xhl {
                return Some(EngineStatus { kind: k, plugin: String::new(), state: None, error: None,
                    file: String::new(), own_loader: None, effects: None, prerequisite: Some(xhl_host(game_dir)), startup_failed: None,
                    startup_skipped: None });
            }
            // in kiln mode the ShroudForge row is kiln-sfi's sfi.json (crate::sfi_state); ShroudForge's own
            // state, effects and startup notes belong to a hosted ShroudForge and are not read
            if k == ModKind::ShroudForge && matches!(crate::sfi_routing::route_of(game_dir), crate::sfi_routing::Route::Interpreter(_)) {
                let (state, error) = crate::sfi_state::engine_state(game_dir);
                return Some(EngineStatus {
                    kind: k,
                    plugin: "kiln-sfi".to_string(),
                    state,
                    error,
                    file: crate::sfi_state::file(game_dir).display().to_string(),
                    own_loader: notes.iter().find(|n| n.loader.kind == k).cloned(),
                    effects: None,
                    prerequisite: None,
                    startup_failed: None,
                    startup_skipped: None,
                });
            }
            let f = game_dir.join("kiln").join("state").join(state_file(k)?);
            let (state, error) = match read_json_checked(game_dir, &f) {
                Ok(state) => (state, None),
                Err(e) => (None, Some(e.message)),
            };
            let effects = (k == ModKind::ShroudForge).then(|| {
                let mut effects = crate::shroudforge::effects(game_dir);
                if effects.state == "current" && state.as_ref().is_some_and(|s|
                    s["runtime"].as_str() == Some("stopped") || matches!(s["mode"].as_str(), Some("off" | "failed" | "not-installed"))) {
                    effects.state = "stopped".into();
                    effects.reason = Some("ShroudForge adapter is not running; previous mod effects are not current".into());
                    effects.mods.clear();
                }
                effects
            });
            Some(EngineStatus {
                kind: k,
                plugin: plugin_of(k).unwrap_or_default().to_string(),
                state,
                error,
                file: f.display().to_string(),
                own_loader: notes.iter().find(|n| n.loader.kind == k).cloned(),
                effects,
                prerequisite: None,
                startup_failed: sf_startup.of(k),
                startup_skipped: sf_startup.skip_of(k),
            })
        })
        .collect()
}

/// Each engine plugin's state file as written (`<game>/kiln/state/<engine>.json`; in kiln mode the ShroudForge row is
/// kiln-sfi's sfi.json), without [`status`]'s own-loader scan and ShroudForge effects: what the launcher's Play page
/// reads every few seconds for the last start's failures ([`crate::start_failures::last_start`]). Unreadable files are
/// left out.
pub fn states(game_dir: &Path) -> Vec<(ModKind, serde_json::Value)> {
    ModKind::ALL
        .into_iter()
        .filter_map(|k| {
            if k == ModKind::ShroudForge && matches!(crate::sfi_routing::route_of(game_dir), crate::sfi_routing::Route::Interpreter(_)) {
                return crate::sfi_state::engine_state(game_dir).0.map(|s| (k, s));
            }
            let f = game_dir.join("kiln").join("state").join(state_file(k)?);
            read_json_checked(game_dir, &f).ok().flatten().map(|s| (k, s))
        })
        .collect()
}

// ---- EML's vanilla backup ----

/// EML's backup of one game data file.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct EmlBackup {
    /// `<exe>.kfc`
    pub file: String,
    /// `<exe>.kfc.bak`
    pub backup: String,
    /// The game's file differs from the shared backup; this does not identify its writer.
    pub patched: bool,
}

/// EML's `<exe>.kfc.bak` backups in the game folder (client `enshrouded`, server `enshrouded_server`).
pub fn eml_backup(game_dir: &Path) -> Result<Vec<EmlBackup>> {
    let mut out = Vec::new();
    for exe in ["enshrouded", "enshrouded_server"] {
        let file = game_dir.join(format!("{exe}.kfc"));
        let bak = game_dir.join(format!("{exe}.kfc.bak"));
        refuse_symlink_path(game_dir, &file)?;
        refuse_symlink_path(game_dir, &bak)?;
        if !bak.exists() || !file.exists() { continue; }
        if !bak.is_file() || !file.is_file() { return Err(Error::invalid("EML backup and game data must be regular files")); }
        let same = crate::hash::sha256_file(&file)?.0 == crate::hash::sha256_file(&bak)?.0;
        out.push(EmlBackup { file: file.display().to_string(), backup: bak.display().to_string(), patched: !same });
    }
    Ok(out)
}

/// Retained for older command callers, but direct shared-backup restoration is unsafe.
/// The archive writer owns receipt verification, resource/container consistency and loader-cache handoff.
/// Keep those operations in that separate component rather than duplicating them in management code.
pub fn eml_restore_vanilla(_game_dir: &Path) -> Result<Vec<String>> {
    Err(Error::new(ErrorCode::Refused,
        "Direct restoration of shared archive backups cannot verify ownership. Disable EML mods and start the game through Kiln: its archive writer restores only output it can prove it wrote (earlier Kiln versions' too); other loaders' data is kept. When it cannot prove that, it leaves the data alone and says why (Logs > Engines); then enable any EML mod for one start and disable it again, or use Steam's \"Verify integrity of game files\"."))
}

#[cfg(all(test, feature = "sfi-scan"))]
mod route_scope_tests {
    use super::*;
    use crate::sfi_routing::Runner;

    std::thread_local! {
        /// Whether each receipt save on this thread was on the interpreter's route ([`operation_interpreter`]).
        pub(super) static SAVED_ON: std::cell::RefCell<Vec<bool>> = const { std::cell::RefCell::new(Vec::new()) };
    }

    /// A play-once start's XHL-Core copies save their receipts on the route the start decided: kiln.json
    /// may say another one by then, and Windows spells the receipts by the route (legacy_receipt_root).
    #[test]
    fn play_once_saves_its_xhl_core_receipts_on_the_starts_route() {
        let root = std::env::temp_dir().join(format!("km-route-scope-once-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let (dirs, game) = (DataDirs::at(root.join("data")), root.join("game"));
        std::fs::create_dir_all(game.join("kiln/plugins")).unwrap();
        std::fs::write(game.join("kiln/plugins/kiln-sfi.dll"), b"interpreter").unwrap();
        std::fs::write(game.join("kiln/kiln.json"), br#"{"shroudforge": {"backend": "hosted"}}"#).unwrap();
        // XHL-Core as a dllmain native mod named dinput8.dll (the markers library::is_xhl_core reads)
        let pkg = root.join("src/XHL-Core");
        std::fs::create_dir_all(&pkg).unwrap();
        let mut marks = b"native-plugin.ini ".to_vec();
        for c in "XHL-Native-Plugin-Host.log".encode_utf16() {
            marks.extend_from_slice(&c.to_le_bytes());
        }
        marks.extend_from_slice(b" XHL-Native-Plugin-Host.log");
        std::fs::write(pkg.join("dinput8.dll"), crate::pe::build_test_dll(&[crate::pe::DINPUT8_EXPORT], &marks)).unwrap();
        std::fs::write(pkg.join("native.json"), br#"{"id":"xhl-core","name":"XHL-Core","version":"2.0.0","phase":"dllmain","dlls":["dinput8.dll"]}"#).unwrap();
        let r = crate::library::import(&dirs, &[pkg], &mut crate::task::NoProgress).unwrap();
        let m = r.imported.iter().chain(&r.existing).find(|m| m.kind == ModKind::Native).cloned().unwrap_or_else(|| panic!("{r:?}"));
        let mut p = crate::profile::create(&dirs, "once", None).unwrap();
        p.mods.native = vec![crate::profile::ProfileMod { id: m.id, version: m.version, hash: m.hash, enabled: true }];
        assert!(!xhl_core_mods(&dirs, &p).is_empty(), "an XHL-Core package");
        SAVED_ON.with(|s| s.borrow_mut().clear());
        place_xhl_core_for_once_routed(&dirs, &p, &game, &Route::Interpreter(Runner::Ready)).unwrap();
        let saved = SAVED_ON.with(|s| s.take());
        assert!(!saved.is_empty() && saved.iter().all(|i| *i), "saved on the start's route, not kiln.json's: {saved:?}");
        // and main's form decides from kiln.json, as before
        place_xhl_core_for_once(&dirs, &p, &game).unwrap();
        let _ = std::fs::remove_dir_all(&root);
    }

    /// The receipts an operation saves are spelled by the operation's route (Windows' legacy spelling,
    /// legacy_receipt_root), never by a route decided again from kiln.json while it runs; outside an operation kiln.json
    /// decides, as before.
    #[test]
    fn a_save_inside_an_operation_uses_its_route() {
        let game = std::env::temp_dir().join(format!("km-route-scope-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&game);
        std::fs::create_dir_all(game.join("kiln/plugins")).unwrap();
        std::fs::write(game.join("kiln/plugins/kiln-sfi.dll"), b"interpreter").unwrap();
        std::fs::write(game.join("kiln/kiln.json"), br#"{"shroudforge": {"backend": "hosted"}}"#).unwrap();
        assert!(!operation_interpreter(&game));
        {
            let _op = RouteScope::enter(&Route::Interpreter(Runner::Ready));
            assert!(operation_interpreter(&game), "the operation's route, not kiln.json's");
            {
                let _inner = RouteScope::enter(&Route::Legacy(Legacy::Selected(crate::sfi_backend::Backend::Hosted)));
                assert!(!operation_interpreter(&game));
            }
            assert!(operation_interpreter(&game), "the outer operation's route comes back");
        }
        assert!(!operation_interpreter(&game));
        std::fs::write(game.join("kiln/kiln.json"), br#"{"preview": ["kiln-sfi.interpreter"], "shroudforge": {"backend": "kiln"}}"#).unwrap();
        assert!(operation_interpreter(&game), "outside an operation: kiln.json, read now");
        let _ = std::fs::remove_dir_all(&game);
    }
}

#[cfg(test)]
#[path = "placement_staging_tests.rs"]
mod placement_staging_tests;

#[cfg(test)]
mod tests {
    use super::*;

    std::thread_local! {
        /// The next [`rename_in`] on this thread fails.
        pub(super) static FAIL_RENAME_IN: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
        /// The next [`save_placements`] on this thread fails.
        pub(super) static FAIL_SAVE_PLACEMENTS: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
        /// [`adopt`] on this thread stops before this step, as a crash would (a panic: nothing is taken back).
        pub(super) static STOP_ADOPT_BEFORE: std::cell::Cell<Option<AdoptStep>> = const { std::cell::Cell::new(None) };
    }

    /// inbox 86: the name an XHL-Core ini is set aside under, read back in any case (a Windows folder, or Wine's, has
    /// one file however it is spelt), and only for XHL-Core's ini.
    #[test]
    fn a_set_aside_ini_is_known_by_its_name_in_any_case() {
        assert_eq!(parked_ini_name("native-plugin.ini.kiln-off"), Some("native-plugin.ini"));
        assert_eq!(parked_ini_name("Native-Plugin.INI.KILN-OFF"), Some("Native-Plugin.INI"));
        for name in ["native-plugin.ini", "native-plugin.ini.kiln-of", "config.ini.kiln-off", ".kiln-off", "native-plugin.ini.kiln-off.bak",
                     "native-plugin.ini.kept-1", "", "é.kiln-off", "ünative-plugin.ini.kiln-off"] {
            assert_eq!(parked_ini_name(name), None, "{name}");
        }
    }

    /// Setting the ini aside and back is a rename in the copy's folder, its bytes as they are; it never overwrites a
    /// file (an ini put back by hand beside the set-aside one, or two inis), and a folder without an ini is left alone.
    #[test]
    fn an_ini_is_set_aside_and_back_by_rename_and_never_over_another_file() {
        let t = std::env::temp_dir().join(format!("km-park-ini-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        let dst = t.join("mods/building-tools");
        std::fs::create_dir_all(&dst).unwrap();
        let game = t.as_path();
        assert_eq!(park_plugin_ini(game, &dst).unwrap(), None, "no ini: nothing to set aside");
        assert_eq!(unpark_plugin_ini(game, &dst).unwrap(), None);
        std::fs::write(dst.join("Native-Plugin.ini"), b"[Plugin]\r\nDll=BuildingTools.dll\r\n[Mine]\r\nKey=1\r\n").unwrap();
        assert_eq!(park_plugin_ini(game, &dst).unwrap(), Some(("Native-Plugin.ini".into(), "Native-Plugin.ini.kiln-off".into())));
        assert!(!has_xhl_plugin_ini(&dst));
        assert_eq!(std::fs::read(dst.join("Native-Plugin.ini.kiln-off")).unwrap(), b"[Plugin]\r\nDll=BuildingTools.dll\r\n[Mine]\r\nKey=1\r\n");
        assert_eq!(park_plugin_ini(game, &dst).unwrap(), None, "set aside already");
        // the player put an ini back by hand: neither file is overwritten, either way
        std::fs::write(dst.join("native-plugin.ini"), b"by hand").unwrap();
        let e = park_plugin_ini(game, &dst).unwrap_err();
        assert!(e.code == ErrorCode::Refused && e.message.contains("is there already"), "{e:?}");
        let e = unpark_plugin_ini(game, &dst).unwrap_err();
        assert!(e.code == ErrorCode::Refused && e.message.contains("again"), "{e:?}");
        assert_eq!(std::fs::read(dst.join("native-plugin.ini")).unwrap(), b"by hand");
        std::fs::remove_file(dst.join("native-plugin.ini")).unwrap();
        assert_eq!(unpark_plugin_ini(game, &dst).unwrap(), Some(("Native-Plugin.ini.kiln-off".into(), "Native-Plugin.ini".into())));
        assert_eq!(std::fs::read(dst.join("Native-Plugin.ini")).unwrap(), b"[Plugin]\r\nDll=BuildingTools.dll\r\n[Mine]\r\nKey=1\r\n");
        #[cfg(unix)]
        {
            // two inis (a Linux folder can hold both spellings): which one XHL-Core reads under Wine is not ours to pick
            std::fs::write(dst.join("native-plugin.ini"), b"other").unwrap();
            assert!(park_plugin_ini(game, &dst).unwrap_err().message.contains("more than one"));
            std::fs::remove_file(dst.join("native-plugin.ini")).unwrap();
            // a link in the ini's place is never renamed
            std::fs::remove_file(dst.join("Native-Plugin.ini")).unwrap();
            std::os::unix::fs::symlink(t.join("elsewhere.ini"), dst.join("native-plugin.ini")).unwrap();
            assert_eq!(park_plugin_ini(game, &dst).unwrap(), None, "a link is no ini of the copy");
            assert!(std::fs::symlink_metadata(dst.join("native-plugin.ini")).unwrap().file_type().is_symlink());
        }
        let _ = std::fs::remove_dir_all(&t);
    }

    #[cfg(windows)]
    #[test]
    fn windows_receipts_refuse_case_distinct_game_folders() {
        use std::os::windows::{fs::OpenOptionsExt, io::AsRawHandle};
        use windows_sys::Win32::Storage::FileSystem::{
            FILE_CASE_SENSITIVE_INFO, FILE_FLAG_BACKUP_SEMANTICS,
            FILE_WRITE_ATTRIBUTES, FileCaseSensitiveInfo, SetFileInformationByHandle,
        };
        let t = std::env::temp_dir().join(format!("km-receipt-case-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        std::fs::create_dir_all(&t).unwrap();
        let directory = std::fs::OpenOptions::new().access_mode(FILE_WRITE_ATTRIBUTES)
            .custom_flags(FILE_FLAG_BACKUP_SEMANTICS).open(&t).unwrap();
        let info = FILE_CASE_SENSITIVE_INFO { Flags: 1 }; // FILE_CS_FLAG_CASE_SENSITIVE_DIR
        let set = unsafe { SetFileInformationByHandle(directory.as_raw_handle(), FileCaseSensitiveInfo,
            (&info as *const FILE_CASE_SENSITIVE_INFO).cast(), std::mem::size_of_val(&info) as u32) };
        if set == 0 {
            let error = std::io::Error::last_os_error();
            drop(directory);
            std::fs::remove_dir_all(&t).unwrap();
            eprintln!("case-sensitive directories unavailable: {error}");
            return;
        }
        drop(directory);
        let (game, other) = (t.join("Game"), t.join("game"));
        std::fs::create_dir_all(game.join("greeneye/sample")).unwrap();
        std::fs::create_dir_all(other.join("greeneye/sample")).unwrap();
        assert_ne!(game.canonicalize().unwrap(), other.canonicalize().unwrap());
        let receipt = Placement {
            path: other.join("greeneye/sample"),
            marker: Marker { format: 1, kind: ModKind::Greeneye, id: "sample".into(), version: "1.0.0".into(), hash: "hash".into() },
            files: Default::default(), extension: None, game_folder: false,
        };
        let valid = check_placement_path(&game, &receipt, &Route::Legacy(crate::sfi_routing::Legacy::Off)).is_ok();
        let found = marker_at(std::slice::from_ref(&receipt), &game.join("greeneye/sample")).is_some();
        let below = crate::winpath::relative_folder(&game, &receipt.path).is_some();
        std::fs::remove_dir_all(&t).unwrap();
        assert!(!valid, "a receipt in a different case-sensitive game is not authorized");
        assert!(!found, "a different folder's receipt does not confer ownership");
        assert!(!below, "link refusal must not skip components of a different root");
    }

    #[cfg(windows)]
    #[test]
    fn windows_receipts_use_the_same_paths_for_validation_and_lookup() {
        let t = std::env::temp_dir().join(format!("km-receipt-spelling-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        std::fs::create_dir_all(t.join("Game/greeneye/sample")).unwrap();
        let game = t.join("Game").canonicalize().unwrap();
        let plain = PathBuf::from(crate::winpath::plain_path(game.to_str().unwrap()).into_owned());
        let route = Route::Legacy(crate::sfi_routing::Legacy::Off);
        let receipt = Placement {
            path: plain.join("greeneye/sample"),
            marker: Marker { format: 1, kind: ModKind::Greeneye, id: "sample".into(), version: "1.0.0".into(), hash: "hash".into() },
            files: Default::default(), extension: None, game_folder: false,
        };
        check_placement_path(&game, &receipt, &route).unwrap();
        for path in [game.join("greeneye/sample"), PathBuf::from(plain.join("GREENEYE/SAMPLE").to_str().unwrap().to_uppercase())] {
            assert_eq!(marker_at(std::slice::from_ref(&receipt), &path), Some(&receipt.marker));
        }
        let other = Placement { path: plain.join("greeneye2/sample"), ..receipt };
        assert!(check_placement_path(&game, &other, &route).is_err(), "a sibling folder is not a placement root");
        std::fs::remove_dir_all(t).unwrap();
    }

    #[test]
    fn receipts_keep_the_older_launchers_shroudforge_spelling_on_disk() {
        let root = r"\\?\C:\Game\mods";
        for kind in [ModKind::ShroudForge, ModKind::Eml] {
            assert_eq!(compatible_receipt_path(r"C:\Game\mods\sample", kind, false, root),
                r"\\?\C:\Game\mods\sample");
        }
        assert_eq!(compatible_receipt_path(r"C:\Game\mods\sample", ModKind::Eml, true, root), r"C:\Game\mods\sample");
        assert_eq!(compatible_receipt_path(r"C:\Game\mods2\sample", ModKind::Eml, false, root), r"C:\Game\mods2\sample");
    }

    #[test]
    fn sf_reads_parent_uses_windows_comparison_only_on_windows() {
        #[cfg(windows)]
        {
            let t = std::env::temp_dir().join(format!("km-sf-parent-{}", std::process::id()));
            std::fs::create_dir_all(t.join("mods")).unwrap();
            let sf = t.join("mods").canonicalize().unwrap();
            let plain = PathBuf::from(crate::winpath::plain_path(sf.to_str().unwrap()).to_uppercase());
            assert!(sf_reads_parent(&plain, &sf, true));
            assert!(sf_reads_parent(&plain, &sf, false));
            assert!(!sf_reads_parent(&t.join("mods2"), &sf, true));
            std::fs::remove_dir_all(t).unwrap();
        }
        #[cfg(not(windows))]
        {
            let plain = Path::new(r"C:\Games\Enshrouded\mods");
            let sf = Path::new(r"\\?\c:\games\enshrouded\MODS");
            assert!(sf_reads_parent(plain, sf, true));
            assert!(!sf_reads_parent(plain, sf, false));
            assert!(!sf_reads_parent(Path::new(r"C:\Games\Enshrouded\mods2"), sf, true));
        }
    }

    /// Receipts a launcher on Windows wrote while it read ShroudForge's `paths.mods` with the verbatim prefix (before
    /// 0.2.0-dev.29) name their copies by the plain spelling the launcher uses now (sf_paths::native_folder), so the
    /// copies stay Kiln's; of two receipts that then name one folder the later one counts. Windows' strings, read on
    /// any system.
    #[test]
    fn receipts_written_with_the_verbatim_prefix_name_their_copies_as_the_launcher_does_now() {
        let t = std::env::temp_dir().join(format!("km-receipts-verbatim-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        let game = t.join("game");
        let receipt = |path: &str, version: &str| serde_json::json!({"path": path, "files": {},
            "marker": {"format": 1, "kind": "shroudforge", "id": "bigstacks", "version": version, "hash": "kdh1:aa"}});
        let mods = r"C:\Games\Enshrouded\mods";
        let list = serde_json::json!([
            receipt(&format!(r"{mods}\bigstacks"), "1.0.0"),
            receipt(&format!(r"\\?\{mods}\bigstacks"), "1.1.0"),
            receipt(&format!(r"\\?\{mods}\more-gliders"), "1.0.0"),
            receipt(r"\\?\Volume{1b3}\mods\x", "1.0.0"),
            receipt("/home/u/game/mods/flat", "1.0.0"),
        ]);
        std::fs::create_dir_all(game.join("kiln/state")).unwrap();
        std::fs::write(placements_file(&game), serde_json::to_vec(&list).unwrap()).unwrap();
        let got: Vec<(String, String)> = placements(&game).unwrap().into_iter()
            .map(|r| (r.path.to_string_lossy().into_owned(), r.marker.version)).collect();
        assert_eq!(got, [(format!(r"{mods}\bigstacks"), "1.1.0".to_string()), (format!(r"{mods}\more-gliders"), "1.0.0".into()),
            (r"\\?\Volume{1b3}\mods\x".into(), "1.0.0".into()), ("/home/u/game/mods/flat".into(), "1.0.0".into())]);
        let _ = std::fs::remove_dir_all(&t);
    }

    /// A ShroudForge package `id` with one setting, as a mod author ships it.
    fn sf_package(dir: &Path, id: &str, version: &str) {
        std::fs::create_dir_all(dir.join("data")).unwrap();
        std::fs::write(dir.join("mod.json"), format!(r#"{{"$schema":"https://bonsaibauer.github.io/shroudforge/schemas/mod.schema.json","schemaVersion":1,"id":"{id}","name":"{id}","version":"{version}","capabilities":["patch"]}}"#)).unwrap();
        std::fs::write(dir.join("extended.mod.json"), "{\n  \"schemaVersion\": 1,\n  \"enabled\": true,\n  \"settings\": {\n    \"stack\": { \"value\": 100, \"label\": \"Stack size\", \"min\": 1, \"max\": 999 }\n  }\n}\n").unwrap();
        std::fs::write(dir.join("data/patch.json"), format!("{{ \"v\": \"{version}\" }}")).unwrap();
    }

    /// A Library with the package, a profile that has it on, and the player's own folder `folder` in the game's mods
    /// folder: a copy of the package as the player extracted it.
    fn own_sf_setup(tmp: &Path, folder: &str) -> (DataDirs, PathBuf, crate::profile::Profile, PathBuf) {
        let dirs = DataDirs::at(tmp.join("data"));
        let game = tmp.join("game");
        let src = tmp.join("src/BigStacks");
        sf_package(&src, "BigStacks", "1.0.0");
        let r = crate::library::import(&dirs, &[src.clone()], &mut crate::task::NoProgress).unwrap();
        let r = r.imported.iter().chain(&r.existing).find(|x| x.kind == ModKind::ShroudForge).cloned().unwrap();
        assert_eq!(r.id, "bigstacks");
        let mut p = crate::profile::create(&dirs, "p", None).unwrap();
        p.mods.shroudforge = vec![crate::profile::ProfileMod { id: r.id, version: r.version, hash: r.hash, enabled: true }];
        let own = game.join("mods").join(folder);
        crate::util::copy_tree(&src, &own).unwrap();
        (dirs, game, p, own)
    }

    /// Every file under `dir` with its bytes (the marker too).
    fn tree(dir: &Path) -> std::collections::BTreeMap<String, Vec<u8>> {
        fn walk(root: &Path, dir: &Path, out: &mut std::collections::BTreeMap<String, Vec<u8>>) {
            for e in std::fs::read_dir(dir).unwrap().flatten() {
                let p = e.path();
                if p.is_dir() { walk(root, &p, out) } else { out.insert(p.strip_prefix(root).unwrap().to_string_lossy().replace('\\', "/"), std::fs::read(&p).unwrap()); }
            }
        }
        let mut out = Default::default();
        walk(dir, dir, &mut out);
        out
    }

    /// A crash at each point of [`adopt`] leaves a folder Kiln reads as the player's own: never a half-owned one that an
    /// activation or a cleanup then switches or deletes. Running it again finishes.
    #[test]
    fn a_stop_at_any_point_of_adopt_leaves_the_players_folder_the_players() {
        for (step, folder) in [(AdoptStep::Rename, "Big Stacks"), (AdoptStep::Marker, "Big Stacks"), (AdoptStep::Receipt, "Big Stacks"),
                               (AdoptStep::Marker, "bigstacks"), (AdoptStep::Receipt, "bigstacks")] {
            let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "adopt-stop").unwrap();
            let (dirs, game, mut p, own) = own_sf_setup(tmp.path(), folder);
            // the player's values: what a wrong cleanup would lose
            crate::shroudforge::set_setting(&own, "stack", &serde_json::json!(250)).unwrap();
            let before = tree(&own);
            STOP_ADOPT_BEFORE.with(|s| s.set(Some(step)));
            let stopped = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| adopt(&dirs, &p, &game, ModKind::ShroudForge, "bigstacks")));
            STOP_ADOPT_BEFORE.with(|s| s.set(None));
            assert!(stopped.is_err(), "{step:?}: the stop was reached");
            // where the folder is now: renamed already unless the stop came before that
            let now = if step == AdoptStep::Rename { own.clone() } else { game.join("mods/bigstacks") };
            assert!(now.is_dir(), "{step:?} {folder}");
            let mut files = tree(&now);
            let marked = files.remove(MARKER).is_some();
            assert_eq!(marked, step == AdoptStep::Receipt, "{step:?}: the marker is written right before the receipt");
            assert_eq!(files, before, "{step:?}: nothing else in the folder changed");
            assert!(placements(&game).unwrap().is_empty(), "{step:?}: no receipt, so it is not Kiln's");
            // the next start: the profile with the mod on, then off, then a cleanup. The folder is the player's in all three
            for on in [true, false] {
                p.mods.shroudforge[0].enabled = on;
                let rep = place(&dirs, &p, &game).unwrap();
                assert_eq!(rep.own, ["shroudforge:bigstacks"], "{step:?} on={on}: {rep:?}");
                assert!(rep.placed.is_empty() && rep.switched.is_empty() && rep.removed.is_empty() && rep.retained.is_empty(), "{step:?}: {rep:?}");
            }
            let cleaned = unplace(&dirs, &game).unwrap();
            assert!(cleaned.removed.is_empty() && cleaned.retained.is_empty(), "{step:?}: {cleaned:?}");
            let mut files = tree(&now);
            files.remove(MARKER);
            assert_eq!(files, before, "{step:?}: untouched by activation and cleanup");
            // and the player's request, again, finishes it
            p.mods.shroudforge[0].enabled = true;
            let done = adopt(&dirs, &p, &game, ModKind::ShroudForge, "bigstacks").unwrap();
            assert_eq!((done.path.clone(), done.already, done.settings_kept.clone()), (game.join("mods/bigstacks"), false, vec!["stack".to_string()]), "{step:?}");
            assert_eq!(owned(&game, &placements(&game).unwrap(), &done.path, ModKind::ShroudForge, "bigstacks").unwrap().unwrap().player, Vec::<String>::new());
        }
    }

    /// A receipt that cannot be written: the marker and the name are taken back, and the folder is as it was.
    #[test]
    fn a_failed_receipt_write_takes_the_marker_and_the_name_back() {
        for folder in ["Big Stacks", "bigstacks"] {
            let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "adopt-fail").unwrap();
            let (dirs, game, p, own) = own_sf_setup(tmp.path(), folder);
            let before = tree(&own);
            FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
            let e = adopt(&dirs, &p, &game, ModKind::ShroudForge, "bigstacks").unwrap_err();
            assert!(e.message.contains("injected receipt write failure"), "{e}");
            assert_eq!(tree(&own), before, "{folder}: as it was, no marker");
            assert_eq!(game.join("mods/bigstacks").exists(), folder == "bigstacks");
            assert!(placements(&game).unwrap().is_empty());
            assert_eq!(place(&dirs, &p, &game).unwrap().own, ["shroudforge:bigstacks"]);
            // a marker that was in the folder before (a stop of an earlier try, an archive that shipped one) comes back as it was
            std::fs::write(own.join(MARKER), b"{ \"stale\": true }").unwrap();
            FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
            adopt(&dirs, &p, &game, ModKind::ShroudForge, "bigstacks").unwrap_err();
            assert_eq!(std::fs::read(own.join(MARKER)).unwrap(), b"{ \"stale\": true }");
        }
    }

    /// A marker write that failed before its rename (a full disk, a flush error) left its temporary file in the player's
    /// folder. That file is Kiln's: the next try does not take it for a file of the player's (which would refuse the folder
    /// as "not the mod's"), clears it, and finishes. A write that fails now leaves nothing behind.
    #[test]
    fn a_failed_marker_write_does_not_block_the_next_try() {
        for folder in ["Big Stacks", "bigstacks"] {
            let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "adopt-marker").unwrap();
            let (dirs, game, p, own) = own_sf_setup(tmp.path(), folder);
            // what the writes of earlier Kilns and of this one leave when they fail before the rename
            std::fs::write(own.join(format!("{MARKER}.tmp")), b"{ \"format\": 1, \"kind\": \"sh").unwrap();
            std::fs::write(own.join(format!(".{MARKER}.00112233aabbccdd.kiln-tmp")), b"").unwrap();
            let rows = own_folders(&dirs, &p, &game).unwrap();
            assert_eq!(rows.iter().map(|r| r.refusal.clone()).collect::<Vec<_>>(), [None], "{folder}: {rows:?}");
            // a write that fails now (the marker's name is taken by a folder): nothing of it is left
            let dst = game.join("mods/bigstacks");
            if folder == "bigstacks" {
                std::fs::create_dir_all(dst.join(MARKER).join("in the way")).unwrap();
                adopt(&dirs, &p, &game, ModKind::ShroudForge, "bigstacks").unwrap_err();
                assert!(std::fs::read_dir(&dst).unwrap().flatten().all(|e| !e.file_name().to_string_lossy().ends_with(".kiln-tmp")), "no temporary file left");
                assert!(placements(&game).unwrap().is_empty());
                std::fs::remove_dir_all(dst.join(MARKER)).unwrap();
            }
            let done = adopt(&dirs, &p, &game, ModKind::ShroudForge, "bigstacks").unwrap();
            assert_eq!((done.path.clone(), done.already), (dst.clone(), false), "{folder}");
            let left: Vec<String> = std::fs::read_dir(&dst).unwrap().flatten().map(|e| e.file_name().to_string_lossy().into_owned()).filter(|n| n.contains(MARKER)).collect();
            assert_eq!(left, [MARKER.to_string()], "{folder}: the marker only, its temporary files are gone");
            assert!(owned(&game, &placements(&game).unwrap(), &done.path, ModKind::ShroudForge, "bigstacks").unwrap().is_some());
        }
    }

    /// The receipt's proof for a cleanup is the file Kiln would have written, so the player's values keep the folder.
    #[test]
    fn extension_with_switch_is_what_set_enabled_writes() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "adopt-ext").unwrap();
        for on in [true, false] {
            let dir = tmp.path().join(format!("p-{on}"));
            sf_package(&dir, "BigStacks", "1.0.0");
            let said = crate::shroudforge::extension_with_switch(&dir, on).unwrap();
            let before = std::fs::read_to_string(dir.join("extended.mod.json")).unwrap();
            assert_eq!(said == before, on, "nothing is written, and the shipped switch is on");
            crate::shroudforge::set_enabled(&dir, on).unwrap();
            assert_eq!(std::fs::read_to_string(dir.join("extended.mod.json")).unwrap(), said);
        }
    }

    /// Greeneye mods of a test Library, by id and version (a stand-in DLL whose bytes differ per version).
    fn greeneye_mod(dirs: &DataDirs, root: &Path, id: &str, version: &str) -> crate::profile::ProfileMod {
        let src = root.join(format!("src-{id}-{version}"));
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("mod.json"), format!(r#"{{"id":"{id}","version":"{version}","dll":"m.dll","side":"client","api":2}}"#)).unwrap();
        std::fs::write(src.join("m.dll"), crate::pe::build_test_dll(&["GreeneyeModStart"], format!("{id} {version}").as_bytes())).unwrap();
        let r = crate::library::import(dirs, &[src], &mut crate::task::NoProgress).unwrap();
        let r = r.imported.iter().chain(&r.existing).find(|x| x.kind == ModKind::Greeneye).cloned().unwrap();
        crate::profile::ProfileMod { id: r.id, version: r.version, hash: r.hash, enabled: true }
    }

    fn greeneye_place(dirs: &DataDirs, game: &Path, mods: Vec<crate::profile::ProfileMod>) -> PlaceReport {
        let mut p = crate::profile::create(dirs, "p", None).unwrap();
        p.mods.greeneye = mods;
        place(dirs, &p, game).unwrap()
    }

    /// Review R3: a receipt write that fails for one Greeneye mod must not leave its change in the receipt list a later
    /// save of the same run writes. Before, the list said version 2 for a copy rolled back to version 1 (Kiln's own
    /// copy then "changed" for good), or had no receipt for a copy whose removal was rolled back (taken for the
    /// player's from then on).
    #[test]
    fn a_failed_greeneye_receipt_write_leaves_the_receipts_as_on_disk() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "greeneye-receipts").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let game = tmp.path().join("game");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        let (a1, b1) = (greeneye_mod(&dirs, tmp.path(), "a", "1.0.0"), greeneye_mod(&dirs, tmp.path(), "b", "1.0.0"));
        let (a2, b2) = (greeneye_mod(&dirs, tmp.path(), "a", "2.0.0"), greeneye_mod(&dirs, tmp.path(), "b", "2.0.0"));
        assert_eq!(greeneye_place(&dirs, &game, vec![a1.clone(), b1.clone()]).placed, ["greeneye:a", "greeneye:b"]);
        // update: a's receipt write fails (its copy goes back to 1.0.0), b's succeeds in the same run
        FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
        let rep = greeneye_place(&dirs, &game, vec![a2.clone(), b2.clone()]);
        assert_eq!(rep.placed, ["greeneye:b"], "{rep:?}");
        assert_eq!(marker(&game.join("greeneye/a")).unwrap().version, "1.0.0");
        let rep = greeneye_place(&dirs, &game, vec![a2.clone(), b2.clone()]);
        assert_eq!((rep.placed.as_slice(), rep.retained.len()), (&["greeneye:a".to_string()][..], 0), "Kiln's copy is still Kiln's: {rep:?}");
        // removal: both switched off; the first receipt write fails (that copy comes back), the second removal succeeds
        // in the same run
        let off = |m: &crate::profile::ProfileMod| crate::profile::ProfileMod { enabled: false, ..m.clone() };
        FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
        let rep = greeneye_place(&dirs, &game, vec![off(&a2), off(&b2)]);
        assert_eq!(rep.removed.len(), 1, "{rep:?}");
        let left = if rep.removed[0] == "greeneye:a" { "b" } else { "a" };
        assert!(game.join("greeneye").join(left).is_dir());
        let rep = greeneye_place(&dirs, &game, vec![off(&a2), off(&b2)]);
        assert_eq!(rep.removed, [format!("greeneye:{left}")], "still Kiln's copy, removed now: {rep:?}");
        assert!(!game.join("greeneye").join(left).exists());
    }

    /// A failed publication rolls back only that mod, keeps its old receipt, and lets the next mod publish.
    #[test]
    fn failed_publication_keeps_its_receipt_and_places_the_next_mod() {
        use crate::own_loaders::{Delivery, OwnLoader, Via};
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "publish-receipts").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let make = |kind: ModKind, id: &str, version: &str, game_folder: bool| {
            let src = tmp.path().join(format!("{}-{id}-{version}-{game_folder}", kind.as_str()));
            std::fs::create_dir_all(&src).unwrap();
            let content = if kind == ModKind::Native { format!("mods/{id}/config.txt") } else { "config.txt".into() };
            std::fs::create_dir_all(src.join(&content).parent().unwrap()).unwrap();
            std::fs::write(src.join(&content), version).unwrap();
            if kind == ModKind::ShroudForge {
                std::fs::write(src.join("mod.json"), format!(r#"{{"id":"{id}","name":"Test","version":"{version}"}}"#)).unwrap();
                std::fs::write(src.join("extended.mod.json"), br#"{"schemaVersion":1,"enabled":true,"settings":{}}"#).unwrap();
            }
            let hash = crate::hash::dirhash(&src).unwrap();
            let rec = ImportRecord { content_hash: None, format: 1, kind, id: id.into(), version: version.into(), hash: hash.clone(), imported: crate::util::now_rfc3339(),
                source: None, size: 0, name: None, side: None, clients: None, file: None, manifest_id: None,
                game_folder: game_folder.then(|| id.into()), loader_part: None };
            crate::library::commit_folder(&dirs, &src, rec, &mut Default::default()).unwrap();
            crate::profile::ProfileMod { id: id.into(), version: version.into(), hash, enabled: true }
        };
        for (kind, folder, game_folder) in [(ModKind::Set, SET_MODS, false), (ModKind::ShroudForge, "mods", false),
            (ModKind::Eml, "mods", false), (ModKind::Emf, "emf/mods", false), (ModKind::Flame, "mods", false),
            (ModKind::Shroudtopia, "mods", false), (ModKind::Eml, "mods", true), (ModKind::Xhl, "mods", true), (ModKind::Native, "mods", true)] {
            let loaders = vec![OwnLoader { kind, engine: crate::engines::Engine::Emf, file: "test.dll".into(), via: Via::Chain,
                folder: folder.into(), delivery: Delivery::Placed }];
            let a1 = make(kind, "a", "1.0.0", game_folder);
            let b1 = make(kind, "b", "1.0.0", game_folder);
            let a2 = make(kind, "a", "2.0.0", game_folder);
            let b2 = make(kind, "b", "2.0.0", game_folder);
            for updating in [false, true] {
                let game = tmp.path().join(format!("game-{}-{game_folder}-{updating}", kind.as_str()));
                let mut p = crate::profile::create(&dirs, &format!("{}-{game_folder}-{updating}", kind.as_str()), None).unwrap();
                if updating {
                    *p.mods.list_mut(kind) = vec![a1.clone(), b1.clone()];
                    place_with(&dirs, &p, &game, &loaders, &crate::sfi_routing::route_of(&game)).unwrap();
                }
                let before = placements(&game).unwrap();
                *p.mods.list_mut(kind) = vec![a2.clone(), b2.clone()];
                FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
                let result = place_with(&dirs, &p, &game, &loaders, &crate::sfi_routing::route_of(&game));
                assert!(result.is_ok(), "one failed publication must not block the next mod: {kind:?}, updating={updating}: {result:?}");
                let rep = result.unwrap();
                assert_eq!(rep.placed, [format!("{}:b", kind.as_str())], "{rep:?}");
                let a = game.join(folder).join("a");
                if updating {
                    assert_eq!(marker(&a).unwrap().version, "1.0.0");
                    assert!(rep.retained.iter().any(|r| r.path == a && r.may_run), "{rep:?}");
                } else {
                    assert!(!a.exists());
                    assert!(rep.warnings.iter().any(|w| w.contains("injected receipt write failure")), "{rep:?}");
                }
                let current = placements(&game).unwrap();
                assert_eq!(serde_json::to_value(current.iter().filter(|r| r.marker.id == "a").collect::<Vec<_>>()).unwrap(),
                    serde_json::to_value(before.iter().filter(|r| r.marker.id == "a").collect::<Vec<_>>()).unwrap());
                assert_eq!(marker(&game.join(folder).join("b")).unwrap().version, "2.0.0");
                let retry = place_with(&dirs, &p, &game, &loaders, &crate::sfi_routing::route_of(&game)).unwrap();
                assert_eq!(retry.placed, [format!("{}:a", kind.as_str())], "retry stays owned: {retry:?}");
            }
        }
    }

    #[test]
    fn failed_sf_switch_rolls_back_its_receipt_and_switches_the_next_mod() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "sf-switch-receipts").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let mut sources = Vec::new();
        for id in ["a", "b"] {
            let src = tmp.path().join(id);
            std::fs::create_dir_all(&src).unwrap();
            std::fs::write(src.join("mod.json"), format!(r#"{{"id":"{id}","name":"Test","version":"1.0.0"}}"#)).unwrap();
            std::fs::write(src.join("extended.mod.json"), br#"{"schemaVersion":1,"launcher":"SF","enabled":true,"settings":{}}"#).unwrap();
            sources.push(src);
        }
        let imported = crate::library::import(&dirs, &sources, &mut crate::task::NoProgress).unwrap();
        assert_eq!(imported.imported.len(), 2, "{imported:?}");
        for listed in [false, true] {
            let game = tmp.path().join(format!("game-{listed}"));
            let mut p = crate::profile::create(&dirs, &format!("switch-{listed}"), None).unwrap();
            p.mods.shroudforge = imported.imported.iter().map(|r| crate::profile::ProfileMod {
                id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true }).collect();
            place(&dirs, &p, &game).unwrap();
            let a = game.join("mods/a");
            let before = files_of(&a);
            let receipt = placements(&game).unwrap().into_iter().find(|r| r.marker.id == "a").unwrap();
            if listed { for m in &mut p.mods.shroudforge { m.enabled = false; } } else { p.mods.shroudforge.clear(); }
            FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
            let result = place(&dirs, &p, &game);
            assert!(result.is_ok(), "one failed SF switch must not block the others: listed={listed}: {result:?}");
            let rep = result.unwrap();
            assert_eq!(rep.switched, ["shroudforge:b"], "{rep:?}");
            assert_eq!(files_of(&a), before, "failed switch is rolled back byte for byte");
            assert!(!crate::shroudforge::read_mod(&game.join("mods/b")).unwrap().enabled);
            assert!(rep.retained.iter().any(|r| r.path == a && r.may_run), "{rep:?}");
            let after = placements(&game).unwrap().into_iter().find(|r| r.marker.id == "a").unwrap();
            assert_eq!(serde_json::to_value(&after).unwrap(), serde_json::to_value(&receipt).unwrap());
            let retry = place(&dirs, &p, &game).unwrap();
            assert_eq!(retry.switched, ["shroudforge:a"], "retry remains owned: {retry:?}");
            assert!(!crate::shroudforge::read_mod(&a).unwrap().enabled);
            assert_eq!(unplace(&dirs, &game).unwrap().removed.len(), 2, "successful switches keep exact cleanup receipts");
        }
    }

    /// inbox 86: the XHL-Core ini of Kiln's ShroudForge copy goes back under its own name only once ShroudForge runs the
    /// copy. A switch that cannot be turned on (its receipt cannot be written) leaves the copy off for ShroudForge and its
    /// ini aside, so XHL-Core does not load the DLL without its ShroudForge side; the next activation does both.
    #[test]
    fn an_xhl_plugin_ini_stays_aside_while_its_shroudforge_switch_cannot_be_turned_on() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "sf-ini-switch").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let src = tmp.path().join("building-tools");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("mod.json"), br#"{"id":"building-tools","name":"Building Tools","version":"0.33.2"}"#).unwrap();
        std::fs::write(src.join("extended.mod.json"), br#"{"schemaVersion":1,"launcher":"SF","enabled":true,"settings":{}}"#).unwrap();
        std::fs::write(src.join("BuildingTools.dll"), crate::pe::build_test_dll(&["XhlPluginEntry"], b"plugin")).unwrap();
        std::fs::write(src.join("native-plugin.ini"), b"[Plugin]\r\nDll=BuildingTools.dll\r\n").unwrap();
        let imported = crate::library::import(&dirs, &[src], &mut crate::task::NoProgress).unwrap();
        let r = imported.imported.iter().find(|r| r.kind == ModKind::ShroudForge).unwrap_or_else(|| panic!("{imported:?}"));
        let game = tmp.path().join("game");
        let mut p = crate::profile::create(&dirs, "ini-switch", None).unwrap();
        p.mods.shroudforge = vec![crate::profile::ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: false }];
        place(&dirs, &p, &game).unwrap();
        let copy = game.join("mods/building-tools");
        assert!(copy.join("native-plugin.ini.kiln-off").is_file() && !has_xhl_plugin_ini(&copy));
        p.mods.shroudforge[0].enabled = true;
        FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
        let rep = place(&dirs, &p, &game).unwrap();
        assert!(!crate::shroudforge::read_mod(&copy).unwrap().enabled && rep.retained.iter().any(|x| x.path == copy), "{rep:?}");
        assert!(!has_xhl_plugin_ini(&copy) && copy.join("native-plugin.ini.kiln-off").is_file(), "XHL-Core would load the DLL alone: {rep:?}");
        let rep = place(&dirs, &p, &game).unwrap();
        assert!(crate::shroudforge::read_mod(&copy).unwrap().enabled && has_xhl_plugin_ini(&copy) && rep.retained.is_empty(), "{rep:?}");
        assert!(!copy.join("native-plugin.ini.kiln-off").exists());
    }

    /// A failure for one stale copy must not leak its rolled-back removal into the next copy's saved receipt list.
    #[test]
    fn failed_stale_removal_keeps_its_receipt_and_removes_the_next_mod() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "stale-receipts").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let profile = crate::profile::create(&dirs, "empty", None).unwrap();
        for (kind, rel, game_folder) in [(ModKind::Set, SET_MODS, false), (ModKind::Eml, "mods", false),
            (ModKind::Emf, "emf/mods", false), (ModKind::Flame, "mods", false), (ModKind::Shroudtopia, "mods", false),
            (ModKind::Native, "mods", true), (ModKind::Xhl, "mods", true), (ModKind::Eml, "mods", true)] {
            let game = tmp.path().join(format!("{}-{game_folder}", kind.as_str()));
            let mut receipts = Vec::new();
            for id in ["a", "b"] {
                let dst = game.join(rel).join(id);
                std::fs::create_dir_all(&dst).unwrap();
                std::fs::write(dst.join("config.txt"), b"defaults").unwrap();
                let marker = Marker { format: 1, kind, id: id.into(), version: "1.0.0".into(), hash: crate::hash::dirhash(&dst).unwrap() };
                crate::util::write_json_atomic(&dst.join(MARKER), &marker).unwrap();
                receipts.push(Placement { path: dst, marker, files: placement_files(&game.join(rel).join(id), kind).unwrap(),
                    extension: None, game_folder });
            }
            save_placements(&game, &receipts).unwrap();
            FAIL_SAVE_PLACEMENTS.with(|f| f.set(true));
            let result = place(&dirs, &profile, &game);
            assert!(result.is_ok(), "one failed receipt must not stop the next removal: {kind:?}: {result:?}");
            let rep = result.unwrap();
            assert_eq!(rep.removed, [format!("{}:b", kind.as_str())], "{rep:?}");
            assert!(rep.retained.iter().any(|r| r.path == game.join(rel).join("a") && r.may_run), "{rep:?}");
            assert_eq!(serde_json::to_value(placements(&game).unwrap()).unwrap(), serde_json::to_value(&receipts[..1]).unwrap());
            assert_eq!(std::fs::read(game.join(rel).join("a/config.txt")).unwrap(), b"defaults");
            assert!(!game.join(rel).join("b").exists());
            let rep = place(&dirs, &profile, &game).unwrap();
            assert_eq!(rep.removed, [format!("{}:a", kind.as_str())], "retry remains owned: {rep:?}");
            assert!(placements(&game).unwrap().is_empty());
        }
    }

    #[test]
    fn parked_settings_directories_never_return_as_live_mod_files() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "parked-settings").unwrap();
        let game = tmp.path();
        let kind = ModKind::Native;
        let key = "package/settings";
        stash_settings(game, kind, key, &[("config.txt/options.ini".into(), b"older settings".to_vec())]).unwrap();
        // A newer version writes a file where the older one had a directory. The old directory is recovery only.
        stash_settings(game, kind, key, &[("config.txt".into(), b"current settings".to_vec())]).unwrap();
        let restored = stashed_settings(game, kind, key).unwrap();
        assert_eq!(restored, [("config.txt".into(), b"current settings".to_vec())], "recovery directories must not be restored");
        drop_stash(game, kind, key, &restored).unwrap();
        assert_eq!(std::fs::read(stash_dir(game, kind, key).join("config.txt.kept-1/options.ini")).unwrap(), b"older settings");
        assert!(!stash_dir(game, kind, key).join("config.txt").exists());
    }

    /// Review R4: when the copy cannot be published after an older Kiln's runtime files were split off the Library entry,
    /// they go back into the entry. Left in the kept folder, the mod ran from the stripped entry, wrote defaults, and
    /// the next placement parked the player's real files as `.kept-1` in favour of those defaults.
    #[test]
    fn a_failed_greeneye_placement_puts_split_files_back() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "greeneye-split-undo").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let game = tmp.path().join("game");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        let a = greeneye_mod(&dirs, tmp.path(), "a", "1.0.0");
        let lib = crate::library::path_of(&dirs, &crate::library::LibraryRef { kind: ModKind::Greeneye, id: a.id.clone(),
            version: a.version.clone(), hash: a.hash.clone() }).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(20));
        std::fs::write(lib.join("settings.ini"), b"the player's real settings").unwrap();
        FAIL_RENAME_IN.with(|f| f.set(true));
        let rep = greeneye_place(&dirs, &game, vec![a.clone()]);
        assert!(rep.placed.is_empty() && !game.join("greeneye/a").exists(), "{rep:?}");
        assert_eq!(std::fs::read(lib.join("settings.ini")).unwrap(), b"the player's real settings", "back in the entry it runs from");
        assert!(!kept_dir(&game, ModKind::Greeneye, "a").join("settings.ini").exists());
        // the next placement takes them along, nothing is parked
        let rep = greeneye_place(&dirs, &game, vec![a.clone()]);
        assert_eq!(rep.placed, ["greeneye:a"], "{rep:?}");
        assert_eq!(std::fs::read(game.join("greeneye/a/settings.ini")).unwrap(), b"the player's real settings");
        assert_eq!(crate::hash::dirhash(&lib).unwrap(), a.hash);
        assert!(files_of(&game.join("kiln")).keys().all(|k| !k.contains(".kept-")), "{:?}", files_of(&game.join("kiln")).keys());
    }


    fn files_of(dir: &Path) -> std::collections::BTreeMap<String, Vec<u8>> {
        let mut out = std::collections::BTreeMap::new();
        let mut stack = vec![dir.to_path_buf()];
        while let Some(d) = stack.pop() {
            for e in std::fs::read_dir(&d).into_iter().flatten().flatten() {
                let p = e.path();
                if p.is_dir() { stack.push(p); continue; }
                out.insert(p.strip_prefix(dir).unwrap().to_string_lossy().into_owned(), std::fs::read(&p).unwrap());
            }
        }
        out
    }

    /// The failure paths of [`copy_in_with`] after staging: the new copy cannot be renamed in, or its receipt cannot be
    /// written with player files carried from the old copy, from the kept folder, or with stashed settings. Each time
    /// the old copy comes back byte for byte and no recovery file is lost or pruned.
    #[test]
    fn failed_publication_restores_the_old_copy_and_keeps_every_recovery_file() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "engine-publish-rollback").unwrap();
        let game = tmp.path();
        let src = game.join("source");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("init.lua"), b"new").unwrap();
        std::fs::write(src.join("notes.txt"), b"new version's notes").unwrap();
        let marker = Marker { format: 1, kind: ModKind::Set, id: "test".into(), version: "2.0.0".into(), hash: crate::hash::dirhash(&src).unwrap() };
        let roots = Roots { data: game, game, route: &crate::sfi_routing::route_of(game) };
        let dst = game.join("shrouded_engine_tweaks/mods/test");
        let kept = kept_dir(game, ModKind::Set, "test");
        let old_copy = || {
            let _ = std::fs::remove_dir_all(&dst);
            std::fs::create_dir_all(&dst).unwrap();
            std::fs::write(dst.join("init.lua"), b"old").unwrap();
            std::fs::write(dst.join("settings.json"), b"player settings").unwrap();
            std::fs::write(dst.join("notes.txt"), b"player notes").unwrap();
        };
        let player = vec!["notes.txt".to_string(), "settings.json".to_string()];
        let injected = |_: &Placement| Err(Error::invalid("injected receipt failure"));

        // 1. the rename into place fails: the old copy is renamed back, the receipt is never written
        old_copy();
        let before = files_of(&dst);
        FAIL_RENAME_IN.with(|f| f.set(true));
        let carry = Carry { from: &dst, entries: player.clone(), from_kept: false };
        let e = copy_in(roots, &src, &dst, &marker, &[], true, Some(carry), |_| panic!("no receipt for a copy that is not in place")).unwrap_err();
        assert!(e.message.contains("placing"), "{e:?}");
        assert_eq!(files_of(&dst), before);

        // 2. the receipt write fails with files carried from the old copy: the old copy is back as it was
        let carry = Carry { from: &dst, entries: player.clone(), from_kept: false };
        assert!(copy_in(roots, &src, &dst, &marker, &[], true, Some(carry), injected).is_err());
        assert_eq!(files_of(&dst), before);

        // 3. ... with files carried from the kept folder: they stay in the kept folder
        std::fs::remove_dir_all(&dst).unwrap();
        std::fs::create_dir_all(&kept).unwrap();
        std::fs::write(kept.join("settings.json"), b"kept settings").unwrap();
        std::fs::write(kept.join("notes.txt"), b"kept notes").unwrap();
        let kept_before = files_of(&kept);
        let carry = kept_carry(game, &kept, ModKind::Set).unwrap();
        assert!(carry.is_some());
        assert!(copy_in(roots, &src, &dst, &marker, &[], true, carry, injected).is_err());
        assert!(!dst.exists());
        assert_eq!(files_of(&kept), kept_before, "nothing leaves the kept folder for a copy that was rolled back");
        std::fs::remove_dir_all(game.join(KEPT_MOD_FILES)).unwrap();

        // 4. ... with stashed settings of a game-folder copy: the old copy is back without them
        let eml = Marker { kind: ModKind::Eml, ..marker.clone() };
        let gdst = game.join("mods/test");
        std::fs::create_dir_all(&gdst).unwrap();
        std::fs::write(gdst.join("config.txt"), b"old copy's settings").unwrap();
        let gbefore = files_of(&gdst);
        let stashed = [("config.txt".to_string(), b"stashed settings".to_vec())];
        assert!(copy_in_with(roots, &src, &gdst, &eml, &[], true, None, &stashed, Some("test"), false, injected).is_err());
        assert_eq!(files_of(&gdst), gbefore);
        // no staging folder is left beside the copies
        for parent in [dst.parent().unwrap(), gdst.parent().unwrap()] {
            let left: Vec<_> = std::fs::read_dir(parent).unwrap().flatten().map(|e| e.file_name().to_string_lossy().into_owned())
                .filter(|n| n.starts_with('.')).collect();
            assert!(left.is_empty(), "{left:?}");
        }
    }

    /// A file put back from the kept folder leaves it only while the kept file still has the bytes that went back: a
    /// value edited there while the copy was published stays.
    #[test]
    fn files_put_back_from_the_kept_folder_leave_it_only_with_the_bytes_that_went_back() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "kept-prune").unwrap();
        let game = tmp.path();
        let src = game.join("source");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("init.lua"), b"code").unwrap();
        let marker = Marker { format: 1, kind: ModKind::Set, id: "test".into(), version: "1.0.0".into(), hash: crate::hash::dirhash(&src).unwrap() };
        let roots = Roots { data: game, game, route: &crate::sfi_routing::route_of(game) };
        let dst = game.join("shrouded_engine_tweaks/mods/test");
        let kept = kept_dir(game, ModKind::Set, "test");
        std::fs::create_dir_all(&kept).unwrap();
        std::fs::write(kept.join("settings.json"), b"earlier").unwrap();
        std::fs::write(kept.join("log.txt"), b"went back").unwrap();
        let carry = kept_carry(game, &kept, ModKind::Set).unwrap();
        let (said, _) = copy_in(roots, &src, &dst, &marker, &[], true, carry, |_| {
            std::fs::write(kept.join("settings.json"), b"edited meanwhile").unwrap();
            Ok(())
        }).unwrap();
        assert_eq!(std::fs::read(dst.join("settings.json")).unwrap(), b"earlier");
        assert_eq!(std::fs::read(kept.join("settings.json")).unwrap(), b"edited meanwhile", "changed recovery bytes are never deleted");
        assert!(!kept.join("log.txt").exists(), "an exact copy went back: {said:?}");
    }

    /// A receipt and matching marker prove content, not that an arbitrary path is a placement destination.
    #[test]
    fn stale_receipts_never_remove_copies_outside_their_engine_folder() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "placement-receipt-roots").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let profile = crate::profile::create(&dirs, "empty", None).unwrap();
        for kind in [ModKind::Eml, ModKind::Emf, ModKind::Flame, ModKind::Shroudtopia,
                     ModKind::Native, ModKind::Xhl, ModKind::Greeneye] {
            for outside in [true, false] {
                let game = tmp.path().join(format!("game-{}-{outside}", kind.as_str()));
                let dst = if outside { tmp.path().join(format!("outside-{}", kind.as_str())) }
                    else { game.join("player-backups/mod") };
                std::fs::create_dir_all(&dst).unwrap();
                std::fs::write(dst.join("config.txt"), b"player backup").unwrap();
                let marker = Marker { format: 1, kind, id: "mod".into(), version: "1.0.0".into(), hash: crate::hash::dirhash(&dst).unwrap() };
                crate::util::write_json_atomic(&dst.join(MARKER), &marker).unwrap();
                let receipt = Placement { path: dst.clone(), marker, files: placement_files(&dst, kind).unwrap(),
                    extension: None, game_folder: matches!(kind, ModKind::Native | ModKind::Xhl) };
                save_placements(&game, &[receipt]).unwrap();
                let rep = place(&dirs, &profile, &game).unwrap();
                assert_eq!(std::fs::read(dst.join("config.txt")).ok().as_deref(), Some(b"player backup".as_slice()),
                    "{} outside={outside}: an invalid receipt must not authorize deletion: {rep:?}", kind.as_str());
                assert!(rep.retained.iter().any(|r| r.path == dst && r.reason.contains("not an engine mod folder")), "{rep:?}");
                assert_eq!(placements(&game).unwrap().len(), 1, "the unverified receipt stays");
            }
        }
    }

    #[test]
    fn settings_files_are_checked_from_the_data_or_game_folder_down() {
        let p = Path::new;
        assert_eq!(config_root(p("/home/u/.local/share/kiln/profiles/p1/config")), p("/home/u/.local/share/kiln"));
        assert_eq!(config_root(p("/games/Enshrouded/kiln/profiles/p1/config")), p("/games/Enshrouded/kiln"));
        assert_eq!(config_root(p("/tmp/x/cfg")), p("/tmp/x/cfg"));
        assert_eq!(library_root(p("/d/kiln/library/shroudtopia/map/1.0.0+abcd1234")), p("/d/kiln"));
        assert_eq!(library_root(p("/tmp/x/map")), p("/tmp/x/map"));
        // a link inside the data dir above the config folder is refused (the old strict check refused it too)
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "config-root").unwrap();
        let data = tmp.path().join("kiln");
        std::fs::create_dir_all(tmp.path().join("elsewhere/p1/config")).unwrap();
        std::fs::create_dir_all(&data).unwrap();
        #[cfg(unix)]
        {
            std::os::unix::fs::symlink(tmp.path().join("elsewhere"), data.join("profiles")).unwrap();
            let cfg = data.join("profiles/p1/config");
            let err = settings(ModKind::Shroudtopia, "map", None, &cfg, None).unwrap_err();
            assert_eq!(err.code, ErrorCode::Refused);
        }
    }

    #[test]
    fn failed_receipt_write_rolls_back_copy_and_removal() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "engine-receipt-rollback").unwrap();
        let src = tmp.path().join("source");
        let dst = tmp.path().join("mods/test");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::create_dir_all(&dst).unwrap();
        std::fs::write(src.join("init.lua"), b"new").unwrap();
        std::fs::write(dst.join("init.lua"), b"old").unwrap();
        let marker = Marker { format: 1, kind: ModKind::Set, id: "test".into(), version: "1.0.0".into(), hash: crate::hash::dirhash(&src).unwrap() };
        let roots = Roots { data: tmp.path(), game: tmp.path(), route: &crate::sfi_routing::route_of(tmp.path()) };
        assert!(copy_in(roots, &src, &dst, &marker, &[], true, None, |_| Err(Error::invalid("injected receipt failure"))).is_err());
        assert_eq!(std::fs::read(dst.join("init.lua")).unwrap(), b"old");
        assert!(remove_copy(tmp.path(), &dst, || Err(Error::invalid("injected receipt failure"))).is_err());
        assert_eq!(std::fs::read(dst.join("init.lua")).unwrap(), b"old");
        std::fs::remove_dir_all(&dst).unwrap();
        assert!(copy_in(roots, &src, &dst, &marker, &[], true, None, |_| Err(Error::invalid("injected receipt failure"))).is_err());
        assert!(!dst.exists());
        std::fs::create_dir_all(&dst).unwrap();
        std::fs::write(dst.join("init.lua"), b"recover me").unwrap();
        let error = remove_copy(tmp.path(), &dst, || {
            std::fs::create_dir_all(&dst).unwrap();
            std::fs::write(dst.join("new-player-file"), b"keep too").unwrap();
            Err(Error::invalid("injected receipt failure"))
        }).unwrap_err();
        let recovery = PathBuf::from(error.detail.unwrap()["recovery"].as_str().unwrap());
        assert_eq!(std::fs::read(recovery.join("removed/init.lua")).unwrap(), b"recover me");
        assert_eq!(std::fs::read(dst.join("new-player-file")).unwrap(), b"keep too");
    }

    #[test]
    fn retaining_files_never_discards_earlier_player_files_or_directories() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "kept-collisions").unwrap();
        let game = tmp.path();
        let src = game.join("mods/test");
        let kept = kept_dir(game, ModKind::Set, "test");
        std::fs::create_dir_all(kept.join("settings.json")).unwrap();
        std::fs::write(kept.join("settings.json/old.txt"), b"earlier directory").unwrap();
        std::fs::write(kept.join("data"), b"earlier file").unwrap();
        std::fs::create_dir_all(src.join("data")).unwrap();
        std::fs::write(src.join("settings.json"), b"latest settings").unwrap();
        std::fs::write(src.join("data/log.txt"), b"latest log").unwrap();
        let player = vec!["data/log.txt".into(), "settings.json".into()];
        keep_player_files(game, &src, ModKind::Set, "test", &player).unwrap();
        assert_eq!(std::fs::read(kept.join("settings.json")).unwrap(), b"latest settings");
        assert_eq!(std::fs::read(kept.join("settings.json.kept-1/old.txt")).unwrap(), b"earlier directory");
        assert_eq!(std::fs::read(kept.join("data/log.txt")).unwrap(), b"latest log");
        assert_eq!(std::fs::read(kept.join("data.kept-1")).unwrap(), b"earlier file");
        std::fs::write(src.join("settings.json"), b"newer settings").unwrap();
        keep_player_files(game, &src, ModKind::Set, "test", &player).unwrap();
        assert_eq!(std::fs::read(kept.join("settings.json.kept-2")).unwrap(), b"latest settings");
        assert_eq!(std::fs::read(kept.join("settings.json")).unwrap(), b"newer settings");
    }

    #[test]
    fn only_documented_shipped_settings_may_change() {
        use std::collections::BTreeMap;
        let before = BTreeMap::from([("config.txt".into(), "old".into()), ("src/mod.lua".into(), "lua".into())]);
        let mut now = before.clone();
        now.insert("config.txt".into(), "player".into());
        now.insert("notes.json".into(), "new".into());
        assert_eq!(player_entries_of(now.clone(), &before, ModKind::Eml).unwrap(), ["config.txt", "notes.json"]);
        assert!(player_entries_of(now.clone(), &before, ModKind::Emf).is_none());
        now.insert("src/mod.lua".into(), "edited".into());
        assert!(player_entries_of(now, &before, ModKind::Eml).is_none());
        assert!(!is_settings_file(ModKind::Eml, "native-plugin.ini"));
        assert!(!is_settings_file(ModKind::Eml, "mod.json"));
    }

    /// inbox 21c: the DLL XHL-Core's native-plugin.ini names, as the XHL packages and AZJ-LootMultiplier write it and as
    /// Windows' ini reading finds it (section and key in any case, UTF-16LE with its BOM). An entry that leaves the
    /// plugin's folder, one in another section, or a commented one names nothing Kiln placed.
    /// A pure XHL plugin (XHL-Vein-Mining as its author ships it: the DLL, XHL-Core's ini, config.txt) in a test
    /// Library, `build` the bytes that make its DLL differ per build; the profile entry for it.
    fn xhl_plugin_mod(dirs: &DataDirs, root: &Path, build: &[u8]) -> crate::profile::ProfileMod {
        let src = root.join(format!("pkg-{}/XHL-Vein-Mining", &crate::hash::sha256_hex(build)[..12]));
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("XHL-Vein-Mining.dll"), crate::pe::build_test_dll(&["XhlPluginEntry"], build)).unwrap();
        std::fs::write(src.join(XHL_PLUGIN_INI), "[Plugin]\nEnabled=1\nDll=XHL-Vein-Mining.dll\n").unwrap();
        std::fs::write(src.join("config.txt"), "radiusMeters=10\n").unwrap();
        let r = crate::library::import(dirs, &[src], &mut crate::task::NoProgress).unwrap();
        let r = r.imported.iter().chain(&r.existing).find(|x| x.kind == ModKind::Xhl).cloned().unwrap_or_else(|| panic!("{r:?}"));
        crate::profile::ProfileMod { id: r.id, version: r.version, hash: r.hash, enabled: true }
    }

    /// A data dir, a game folder and a profile with the XHL plugin of build "v1", placed.
    fn xhl_placed(tmp: &Path) -> (DataDirs, PathBuf, crate::profile::Profile) {
        let dirs = DataDirs::at(tmp.join("data"));
        let game = tmp.join("game");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        let mut p = crate::profile::create(&dirs, "p", None).unwrap();
        p.mods.xhl = vec![xhl_plugin_mod(&dirs, tmp, b"v1")];
        let rep = place(&dirs, &p, &game).unwrap();
        assert_eq!(rep.placed, ["xhl:xhl-vein-mining"], "{rep:?}");
        (dirs, game, p)
    }

    /// Codex review 1: what a switched-off copy holds of the player's is on disk before the copy goes. Its settings
    /// (the stash) and the other files it wrote (the kept folder) are flushed, with the names of their folders, before
    /// the receipt that removes the copy is written; a stop right after the removal loses none of them.
    #[test]
    fn a_switched_off_copys_settings_are_durable_before_the_copy_goes() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "xhl-durable-stash").unwrap();
        let (dirs, game, mut p) = xhl_placed(tmp.path());
        let copy = game.join("mods/XHL-Vein-Mining");
        std::fs::write(copy.join("config.txt"), "radiusMeters=12\n").unwrap();
        std::fs::write(copy.join(XHL_PLUGIN_INI), "[Plugin]\nEnabled=1\nDll=XHL-Vein-Mining.dll\nRadius=3\n").unwrap();
        std::fs::write(copy.join("XHL-Vein-Mining.log"), "written by the plugin").unwrap();
        p.mods.xhl[0].enabled = false;
        let (rep, events) = crate::durable::recording(|| place(&dirs, &p, &game).unwrap());
        assert!(!copy.exists() && rep.removed == ["xhl:xhl-vein-mining"], "{rep:?}");
        let receipts = placements_file(&game);
        let removed_at = events.iter().rposition(|e| matches!(e, crate::durable::Event::Journal { path, .. } if *path == receipts))
            .unwrap_or_else(|| panic!("no receipt write: {events:?}"));
        let (stash, kept) = (stash_dir(&game, ModKind::Xhl, "xhl-vein-mining"), kept_dir(&game, ModKind::Xhl, "xhl-vein-mining"));
        let before = |e: crate::durable::Event| events.iter().position(|x| *x == e).is_some_and(|i| i < removed_at);
        for file in [stash.join("config.txt"), stash.join(XHL_PLUGIN_INI), kept.join("XHL-Vein-Mining.log")] {
            assert!(before(crate::durable::Event::File(file.clone())), "{} is not flushed before the copy goes: {events:?}", file.display());
        }
        for dir in [&stash, &kept, &stash.parent().unwrap().to_path_buf(), &kept.parent().unwrap().to_path_buf()] {
            assert!(before(crate::durable::Event::Dir(dir.clone())), "{}'s names are not flushed before the copy goes: {events:?}", dir.display());
        }
    }

    /// Codex review 2: an update stopped after the new copy was published and before its receipt was written. The new
    /// copy holds the player's native-plugin.ini and config.txt, carried over as their settings. Recovery reads the
    /// copy as placement does, so it takes the published copy for Kiln's: it stays Kiln's, and switched off it goes.
    #[test]
    fn an_update_stopped_after_publishing_an_edited_plugin_ini_is_recovered_as_kilns_copy() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "xhl-recover-ini").unwrap();
        let (dirs, game, mut p) = xhl_placed(tmp.path());
        let copy = game.join("mods/XHL-Vein-Mining");
        let mine = "[Plugin]\nEnabled=1\nDll=XHL-Vein-Mining.dll\nRadius=3\n";
        std::fs::write(copy.join(XHL_PLUGIN_INI), mine).unwrap();
        std::fs::write(copy.join("config.txt"), "radiusMeters=12\n").unwrap();
        p.mods.xhl[0] = xhl_plugin_mod(&dirs, tmp.path(), b"v2");
        crate::kept::hooks::STOP_AT.with(|s| s.set(Some(crate::kept::Step::Published)));
        let stopped = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| { let _ = place(&dirs, &p, &game); })).is_err();
        crate::kept::hooks::STOP_AT.with(|s| s.set(None));
        assert!(stopped, "the update did not reach Published");
        let rep = place(&dirs, &p, &game).unwrap();
        assert!(rep.kept == ["xhl:xhl-vein-mining"] && rep.retained.is_empty() && rep.own.is_empty() && rep.placed.is_empty(), "{rep:?}");
        assert_eq!(marker(&copy).map(|m| m.hash), Some(p.mods.xhl[0].hash.clone()), "the published copy");
        assert_eq!(std::fs::read_to_string(copy.join(XHL_PLUGIN_INI)).unwrap(), mine);
        p.mods.xhl[0].enabled = false;
        let rep = place(&dirs, &p, &game).unwrap();
        assert!(!copy.exists() && rep.retained.is_empty(), "switched off, XHL-Core must not find it: {rep:?}");
        assert_eq!(std::fs::read_to_string(stash_dir(&game, ModKind::Xhl, "xhl-vein-mining").join(XHL_PLUGIN_INI)).unwrap(), mine);
    }

    /// Codex review 5: an edited native-plugin.ini is a setting only while it names a DLL Kiln placed, unchanged. One
    /// that points XHL-Core at an EML package's manifest or Lua (files Kiln placed, unchanged) is code.
    #[test]
    fn an_edited_plugin_ini_is_a_setting_only_while_it_names_kilns_dll() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "xhl-ini-dll").unwrap();
        let dst = tmp.path().join("XHL-A");
        std::fs::create_dir_all(dst.join("src")).unwrap();
        std::fs::write(dst.join("mod.json"), r#"{"id":"xhl-a","version":"1.0.0"}"#).unwrap();
        std::fs::write(dst.join("src/mod.lua"), "return {}").unwrap();
        std::fs::write(dst.join("XHL-A.dll"), crate::pe::build_test_dll(&["XhlPluginEntry"], b"a")).unwrap();
        std::fs::write(dst.join(XHL_PLUGIN_INI), "[Plugin]\nDll=XHL-A.dll\n").unwrap();
        let receipt = Placement { path: dst.clone(), marker: Marker { format: 1, kind: ModKind::Eml, id: "xhl-a".into(),
            version: "1.0.0".into(), hash: "kdh1:00".into() }, files: placement_files(&dst, ModKind::Eml).unwrap(), extension: None, game_folder: true };
        for (ini, setting) in [("[Plugin]\nDll=XHL-A.dll\nEnabled=0\n", true), ("[Plugin]\nDll=mod.json\n", false),
                               ("[Plugin]\nDll=src/mod.lua\n", false), ("[Plugin]\nDll=Other.dll\n", false)] {
            std::fs::write(dst.join(XHL_PLUGIN_INI), ini).unwrap();
            let now = placement_files(&dst, ModKind::Eml).unwrap();
            assert_eq!(plugin_ini_is_setting(&dst, XHL_PLUGIN_INI, &receipt, &now), setting, "{ini:?}");
        }
    }

    #[test]
    fn the_dll_an_xhl_plugin_ini_names() {
        let utf16 = |s: &str| [0xFFu8, 0xFE].into_iter().chain(s.encode_utf16().flat_map(u16::to_le_bytes)).collect::<Vec<u8>>();
        let wide = utf16("[Plugin]\r\nDll=Wide.dll\r\n");
        let cases: [(&[u8], Option<&str>); 10] = [
            (b"[Plugin]\r\nEnabled=1\r\nDll=XHL-Area-Harvest.dll\r\n\r\n[Planting]\r\nMode=Row\r\n", Some("XHL-Area-Harvest.dll")),
            (b"; AZJ LootMultiplier\n\n[Plugin]\nname = AZJ\ndll = AZJ-LootMultiplier.dll\nenabled = true\n", Some("AZJ-LootMultiplier.dll")),
            (b"\xEF\xBB\xBF[ plugin ]\nDLL=\".\\bin\\X.dll\"\n", Some("bin/X.dll")),
            (&wide, Some("Wide.dll")),
            (b"[Other]\nDll=Other.dll\n[Plugin]\nEnabled=1\n", None),
            (b"[Plugin]\n;Dll=Commented.dll\n", None),
            (b"[Plugin]\nDll=..\\\\outside.dll\n", None),
            (b"[Plugin]\nDll=C:\\\\Games\\\\x.dll\n", None),
            (b"[Plugin]\nDll=\n", None),
            (b"player edited code", None),
        ];
        for (text, dll) in cases {
            assert_eq!(xhl_ini_dll(text).as_deref(), dll, "{:?}", String::from_utf8_lossy(text));
        }
    }

    /// manage-import F5, native-core-sf F4: one table of folder names for the three validators of Copy mode's
    /// `../mods/<folder>` (this one, native/core/tests/profile_test.cpp, schema/tests/profile_review.mjs).
    #[test]
    fn game_folder_names_follow_the_shared_table() {
        let file = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../schema/fixtures/profile/game-folder-names.json");
        let t: serde_json::Value = serde_json::from_slice(&std::fs::read(file).unwrap()).unwrap();
        let mut n = 0;
        for (verdict, want) in [("accept", true), ("reject", false)] {
            for name in t[verdict].as_array().unwrap() {
                let name = name.as_str().unwrap();
                assert_eq!(is_game_folder_name(name), want, "{verdict}: {name:?}");
                n += 1;
            }
        }
        assert!(n > 50);
    }

    #[test]
    fn schema_from_values_types() {
        let s = schema_from_values(&serde_json::json!({ "active": true, "zoom": 2, "alpha": 0.5, "title": "x" }));
        assert_eq!(s["properties"]["active"]["type"], "boolean");
        assert_eq!(s["properties"]["zoom"]["type"], "integer");
        assert_eq!(s["properties"]["alpha"]["type"], "number");
        assert_eq!(s["properties"]["title"]["type"], "string");
    }

    /// An EMF Lua mod (Beastmaster's mod.json keys, shortened) of `version` in a test Library; the profile entry for it.
    pub(super) fn emf_lua_mod(dirs: &DataDirs, root: &Path, version: &str) -> crate::profile::ProfileMod {
        let src = root.join(format!("pkg-{version}/beastmaster"));
        std::fs::create_dir_all(&src).unwrap();
        std::fs::write(src.join("mod.json"), format!(r#"{{"id":"beastmaster","name":"Beastmaster","version":"{version}","emf":14,"main":"main.lua"}}"#)).unwrap();
        std::fs::write(src.join("main.lua"), format!("-- {version}\n")).unwrap();
        let r = crate::library::import(dirs, &[src], &mut crate::task::NoProgress).unwrap();
        let r = r.imported.iter().chain(&r.existing).find(|x| x.kind == ModKind::Emf).cloned().unwrap_or_else(|| panic!("{r:?}"));
        crate::profile::ProfileMod { id: r.id, version: r.version, hash: r.hash, enabled: true }
    }

    /// inbox 61 review: EMF's lua mod reads a Lua mod only in emf/mods/<folder>, and activation leaves a folder there that
    /// is not Kiln's to replace as it is. A first copy whose placement stopped after it was published and before its
    /// receipt (a marker and no receipt: the player's, as markers never grant ownership), and Kiln's copy that stays
    /// because the player edited it, are what the profile runs: naming the Library entry, which EMF's lua mod never
    /// finds, ran nothing while the result said the folder is used or may still run.
    #[test]
    fn the_emf_lua_mod_folder_activation_leaves_is_the_one_the_profile_runs() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "emf-lua-left").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let game = tmp.path().join("game");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        let mut p = crate::profile::create(&dirs, "p", None).unwrap();
        p.mods.emf = vec![emf_lua_mod(&dirs, tmp.path(), "1.0.0")];
        let copy = game.join("emf/mods/beastmaster");
        crate::kept::hooks::STOP_AT.with(|s| s.set(Some(crate::kept::Step::Published)));
        let stopped = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| { let _ = place(&dirs, &p, &game); })).is_err();
        crate::kept::hooks::STOP_AT.with(|s| s.set(None));
        assert!(stopped && copy.join("main.lua").is_file() && marker(&copy).is_some(), "the first placement did not reach Published");
        let rep = place(&dirs, &p, &game).unwrap();
        assert!(rep.own == ["emf:beastmaster"] && rep.placed.is_empty(), "{rep:?}");
        assert_eq!(game_path_of(&dirs, ModKind::Emf, &p.mods.emf[0], &game), Some(copy.clone()));
        // Kiln's own copy: placed, and updated with the profile
        std::fs::remove_dir_all(&copy).unwrap();
        let rep = place(&dirs, &p, &game).unwrap();
        assert_eq!(rep.placed, ["emf:beastmaster"], "{rep:?}");
        p.mods.emf = vec![emf_lua_mod(&dirs, tmp.path(), "2.0.0")];
        let rep = place(&dirs, &p, &game).unwrap();
        assert_eq!(rep.placed, ["emf:beastmaster"], "{rep:?}");
        assert_eq!((marker(&copy).map(|m| m.version), std::fs::read_to_string(copy.join("main.lua")).unwrap()),
            (Some("2.0.0".to_string()), "-- 2.0.0\n".to_string()));
        assert_eq!(game_path_of(&dirs, ModKind::Emf, &p.mods.emf[0], &game), Some(copy.clone()));
        // ... edited by the player, while the profile moves to another version: it stays, and runs
        std::fs::write(copy.join("main.lua"), "-- mine\n").unwrap();
        p.mods.emf = vec![emf_lua_mod(&dirs, tmp.path(), "3.0.0")];
        let rep = place(&dirs, &p, &game).unwrap();
        assert!(rep.retained.iter().any(|r| r.path == copy) && rep.placed.is_empty(), "{rep:?}");
        assert_eq!(std::fs::read_to_string(copy.join("main.lua")).unwrap(), "-- mine\n");
        assert_eq!(game_path_of(&dirs, ModKind::Emf, &p.mods.emf[0], &game), Some(copy.clone()));
        // switched off: none, and the edited copy stays as it is
        p.mods.emf[0].enabled = false;
        place(&dirs, &p, &game).unwrap();
        assert_eq!(game_path_of(&dirs, ModKind::Emf, &p.mods.emf[0], &game), None);
        assert!(copy.join("main.lua").is_file());
    }

    /// inbox 61 review: Deactivate and uninstall (unplace) take Kiln's copy of an EMF Lua mod out of emf/mods also when
    /// the mod added a file to it, as a switch-off does: left there, kiln-emf's drop-in scan would run it without the
    /// profile. What the mod added waits in kept_dir and comes back with the next placement; the player's own folder
    /// beside it stays as it is.
    #[test]
    fn unplace_takes_an_emf_lua_mods_copy_out_and_keeps_what_the_mod_added() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "emf-lua-unplace").unwrap();
        let dirs = DataDirs::at(tmp.path().join("data"));
        let game = tmp.path().join("game");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        let mut p = crate::profile::create(&dirs, "p", None).unwrap();
        p.mods.emf = vec![emf_lua_mod(&dirs, tmp.path(), "1.0.0")];
        assert_eq!(place(&dirs, &p, &game).unwrap().placed, ["emf:beastmaster"]);
        let copy = game.join("emf/mods/beastmaster");
        std::fs::write(copy.join("notes.txt"), "mine").unwrap();
        let own = game.join("emf/mods/kill_counter");
        std::fs::create_dir_all(&own).unwrap();
        std::fs::write(own.join("mod.json"), r#"{"id":"kill_counter","name":"Kill Counter","version":"1.0.0","emf":14,"main":"main.lua"}"#).unwrap();
        std::fs::write(own.join("main.lua"), "-- the player's\n").unwrap();
        let cleaned = unplace(&dirs, &game).unwrap();
        assert!(cleaned.removed == [copy.clone()] && cleaned.retained.is_empty() && !cleaned.kept_files.is_empty(), "{cleaned:?}");
        assert!(!copy.exists() && std::fs::read_to_string(own.join("main.lua")).unwrap() == "-- the player's\n");
        assert_eq!(std::fs::read_to_string(kept_dir(&game, ModKind::Emf, "beastmaster").join("notes.txt")).unwrap(), "mine");
        assert_eq!(place(&dirs, &p, &game).unwrap().placed, ["emf:beastmaster"]);
        assert_eq!(std::fs::read_to_string(copy.join("notes.txt")).unwrap(), "mine");
    }

    #[test]
    fn every_imported_kind_has_an_explicit_execution_or_companion_contract() {
        for k in IMPORTED {
            if k == ModKind::Xhl {
                assert!(plugin_of(k).is_none() && state_file(k).is_none() && k.engine().is_none());
            } else {
                assert!(plugin_of(k).is_some(), "{k:?}");
                assert!(state_file(k).is_some(), "{k:?}");
            }
            assert!(k.is_engine());
            assert!(default_side(k) == (Side::Server, Clients::None) || runs_yet(k), "{k:?}");
        }
        // every engine kind but EMF (Kiln's own emf kind) has an importer
        for k in ModKind::ALL.into_iter().filter(|k| k.is_engine() && *k != ModKind::Emf) {
            assert!(IMPORTED.contains(&k), "{k:?}");
        }
    }

    /// The Live settings card's key list (0.2.0-dev.32.3): INI sections, plain key=value lines, a Lua table; comments,
    /// spacing, order and quotes do not count; a line of another shape makes the file "no key list".
    #[test]
    fn config_keys_read_ini_plain_and_lua_shapes() {
        let ini = config_keys(b"; comment\n[Workshop]\r\nSpeed = 20 ; the multiplier\n\n[Other]\nname=\"Ann\"\n").unwrap();
        assert_eq!(ini.get("workshop\0speed"), Some(&(Some("Workshop".into()), "Speed".into(), "20".into())));
        assert_eq!(ini.get("other\0name").map(|v| v.2.as_str()), Some("Ann"));
        let lua = config_keys(b"-- settings\nreturn {\n  speed = 2,\n  radius = 'far',\n}\n").unwrap();
        assert_eq!(lua.get("\0speed").map(|v| v.2.as_str()), Some("2"));
        assert_eq!(lua.get("\0radius").map(|v| v.2.as_str()), Some("far"));
        assert_eq!(config_keys(b"\xEF\xBB\xBFa: 1\n").unwrap().get("\0a").map(|v| v.2.as_str()), Some("1"));
        let utf16: Vec<u8> = [0xFF, 0xFE].into_iter().chain("k=v\r\n".encode_utf16().flat_map(u16::to_le_bytes)).collect();
        assert_eq!(config_keys(&utf16).unwrap().get("\0k").map(|v| v.2.as_str()), Some("v"));
        assert!(config_keys(b"just words\n").is_none());
        assert!(config_keys(b"= no key\n").is_none());
        assert!(config_keys(&[0xC3, 0x28]).is_none(), "no text");
    }

    #[test]
    fn config_diff_names_the_changed_keys_or_says_differs_without_a_list() {
        // HadToRegister's Workshop Speed: 2 in the game folder, 20 in the package
        let (differs, keyed, keys) = config_diff(Some(b"multiplier=2\nlog=1\n"), Some(b"# defaults\nmultiplier = 20\nnew=on\nlog=1\n"));
        assert!(differs && keyed);
        assert_eq!(keys, vec![
            ChangedKey { section: None, key: "multiplier".into(), live: Some("2".into()), default: Some("20".into()) },
            ChangedKey { section: None, key: "new".into(), live: None, default: Some("on".into()) },
        ]);
        // only comments, order and spacing differ: the same values
        assert_eq!(config_diff(Some(b"b=2\na = 1\n"), Some(b"; x\na=1\r\nb = 2")), (false, true, vec![]));
        // a key in another case is the same key (Windows reads INI keys so)
        assert_eq!(config_diff(Some(b"Speed=3"), Some(b"speed=3")).0, false);
        // no key = value text: other bytes differ, line endings aside
        assert_eq!(config_diff(Some(b"free text\r\nmore"), Some(b"free text\nmore\n")), (false, false, vec![]));
        assert_eq!(config_diff(Some(b"free text"), Some(b"other text")), (true, false, vec![]));
        // no live file: the mod runs with its built-in values; nothing shipped: nothing to compare with
        assert_eq!(config_diff(None, Some(b"a=1")), (true, false, vec![]));
        assert_eq!(config_diff(Some(b"a=1"), None), (false, false, vec![]));
    }

    /// A kept copy of a hostile or huge number never makes the next number overflow: the next one follows it, and past the
    /// largest number Kiln refuses with nothing kept or changed.
    #[test]
    fn kept_config_numbers_never_overflow() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "kept-numbers").unwrap();
        let game = tmp.path().join("game");
        let dir = kept_dir(&game, ModKind::Eml, "speedy");
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join(format!("config.txt.kept-{}", u32::MAX)), b"a=1").unwrap();
        let next = keep_config(&game, ModKind::Eml, "speedy", "config.txt", b"a=2").unwrap();
        assert_eq!(next.file_name().unwrap().to_str().unwrap(), format!("config.txt.kept-{}", u64::from(u32::MAX) + 1));
        std::fs::write(dir.join(format!("config.txt.kept-{}", u64::MAX)), b"a=3").unwrap();
        let err = keep_config(&game, ModKind::Eml, "speedy", "config.txt", b"a=4").unwrap_err();
        assert_eq!(err.code, ErrorCode::Refused, "{err:?}");
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 3, "nothing more kept");
    }

    /// A file over the read limit is never read as `key = value` text, whatever its first bytes are.
    #[test]
    fn a_config_over_the_read_limit_is_compared_by_its_bytes_alone() {
        let tmp = crate::library::TempDir::new(&std::env::temp_dir(), "huge-config").unwrap();
        let (a, b) = (tmp.path().join("a.txt"), tmp.path().join("b.txt"));
        let huge: Vec<u8> = b"speed=2\n".iter().copied().cycle().take(MAX_CONFIG as usize + 8).collect();
        std::fs::write(&a, &huge).unwrap();
        std::fs::write(&b, b"speed=2\n").unwrap();
        assert_eq!(read_config(&a).unwrap(), Some(ConfigFile::Oversize(huge.len() as u64)));
        assert_eq!(file_diff(read_config(&a).unwrap().as_ref(), &a, read_config(&b).unwrap().as_ref(), &b).unwrap(), (true, false, vec![]));
        assert_eq!(file_diff(read_config(&a).unwrap().as_ref(), &a, read_config(&a).unwrap().as_ref(), &a).unwrap(), (false, false, vec![]));
        assert_eq!(file_diff(None, &a, read_config(&a).unwrap().as_ref(), &a).unwrap(), (true, false, vec![]));
        assert_eq!(file_diff(read_config(&a).unwrap().as_ref(), &a, None, &b).unwrap(), (false, false, vec![]));
        assert_eq!(config_bytes(&a, "keeps").unwrap_err().code, ErrorCode::Refused);
        assert_eq!(config_bytes(&b, "keeps").unwrap(), Some(b"speed=2\n".to_vec()));
    }

    #[test]
    fn only_config_txt_and_ini_can_be_reset_or_restored() {
        assert_eq!(config_name("CONFIG.TXT").unwrap(), "config.txt");
        assert_eq!(config_name("config.ini").unwrap(), "config.ini");
        for bad in ["mod.json", "../config.txt", "native-plugin.ini", ""] {
            assert_eq!(config_name(bad).unwrap_err().code, ErrorCode::InvalidArgument, "{bad}");
        }
    }
}
