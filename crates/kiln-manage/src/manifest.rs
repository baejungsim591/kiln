//! `kiln.mod.json` (a port of managed/Kiln.Host/Manifest.cs; parity: schema/fixtures/manifest) and `native.json`
//! (schema/native.schema.json). Both allow `//` comments and trailing commas. Also the small enums every format
//! shares (side, clients, mod kind).

use crate::jsonc::{self, JValue, Node};
use crate::semver::{SemVersion, VersionRange};
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::Path;

pub const KILN_MANIFEST: &str = "kiln.mod.json";
pub const NATIVE_MANIFEST: &str = "native.json";

/// Where a mod loads (manifest `side`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Side {
    Server,
    Client,
    Both,
}

/// The side a process runs as.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum RunSide {
    Server,
    Client,
}

/// What joining players need (manifest `clients`): none | kiln | mod.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Clients {
    None,
    Kiln,
    Mod,
}

impl Clients {
    /// The default when a manifest has no `clients`: server -> none, client/both -> mod.
    pub fn default_for(side: Side) -> Clients {
        if side == Side::Server { Clients::None } else { Clients::Mod }
    }
}

/// Library / profile kinds (`library/<kind>/`, profile.json `mods.<kind>`). The first four are Kiln's own; the rest
/// hold mods made for other engines, run by Kiln's plugin or placed for an external host (XHL-Core) (docs/kiln/engines.md, "Library kinds").
/// Every engine kind has a Library importer (engine_mods::IMPORTED); Ember's mods are held but don't run yet (Ember has
/// published no mod ABI, docs/kiln/engines/ember.md).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ModKind {
    Kiln,
    Native,
    Plugin,
    Emf,
    /// EML data/Lua mods (`mod.json` + `src/mod.lua`), run by kiln-eml (GPL plugin).
    Eml,
    /// Non-executable companions placed in `<game>/mods/<original>/`; only the separately installed XHL-Core loads them.
    Xhl,
    /// ShroudForge packages, run by kiln-shroudforge from ShroudForge's mods folder.
    #[serde(rename = "shroudforge")]
    ShroudForge,
    /// Shrouded Engine Tweaks Lua mods, run by kiln-set from `shrouded_engine_tweaks/mods`.
    Set,
    /// Greeneye Loader DLL mods, run by kiln-greeneye.
    Greeneye,
    /// Flame mods (Creative Mode), run by kiln-flame.
    Flame,
    /// Shroudtopia / Shroudweave DLL mods, run by kiln-shroudtopia.
    Shroudtopia,
    /// Enshwick mods (DLL mods, `pack.toml` data packs and Luau mods), run by kiln-enshwick from `<game>/mods/<id>/`.
    Enshwick,
    /// shroudlink server mod DLLs, run by kiln-shroudlink (shroudlink's own server core).
    Shroudlink,
    /// Ember server SDK mods (one library per folder), found and reported by kiln-ember; not run until Ember publishes
    /// its mod ABI.
    Ember,
    /// Packages for AndyPimms' Enshrouded ModLoader (a DLL with a `<file>.dll.mod` manifest, ABI 1: CarryOn, Belt
    /// Lantern), run by kiln-dllmod from Kiln's copy in `<game>/Mods/EnshroudedModLoader/<id>/`.
    Dllmod,
}

impl ModKind {
    pub const ALL: [ModKind; 15] = [
        ModKind::Kiln,
        ModKind::Native,
        ModKind::Plugin,
        ModKind::Emf,
        ModKind::Eml,
        ModKind::Xhl,
        ModKind::ShroudForge,
        ModKind::Set,
        ModKind::Greeneye,
        ModKind::Flame,
        ModKind::Shroudtopia,
        ModKind::Enshwick,
        ModKind::Shroudlink,
        ModKind::Ember,
        ModKind::Dllmod,
    ];
    /// Kiln's own kinds (kiln-core's `kiln.profile` service counts these: KILN_PROFILE_KIND_*).
    pub const CORE: [ModKind; 4] = [ModKind::Kiln, ModKind::Native, ModKind::Plugin, ModKind::Emf];

    pub fn as_str(self) -> &'static str {
        match self {
            ModKind::Kiln => "kiln",
            ModKind::Native => "native",
            ModKind::Plugin => "plugin",
            ModKind::Emf => "emf",
            ModKind::Eml => "eml",
            ModKind::Xhl => "xhl",
            ModKind::ShroudForge => "shroudforge",
            ModKind::Set => "set",
            ModKind::Greeneye => "greeneye",
            ModKind::Flame => "flame",
            ModKind::Shroudtopia => "shroudtopia",
            ModKind::Enshwick => "enshwick",
            ModKind::Shroudlink => "shroudlink",
            ModKind::Ember => "ember",
            ModKind::Dllmod => "dllmod",
        }
    }

    /// `"eml"` -> Eml (the profile/library folder names).
    pub fn parse(s: &str) -> Option<ModKind> {
        ModKind::ALL.into_iter().find(|k| k.as_str() == s)
    }

    /// A kind for another engine's mods (not one of Kiln's own four).
    pub fn is_engine(self) -> bool {
        !ModKind::CORE.contains(&self)
    }

    /// The engine whose plugin runs this kind (EMF for `emf`; None for Kiln's own kinds and non-executable XHL companions).
    pub fn engine(self) -> Option<crate::engines::Engine> {
        use crate::engines::Engine;
        Some(match self {
            ModKind::Kiln | ModKind::Native | ModKind::Plugin | ModKind::Xhl => return None,
            ModKind::Emf => Engine::Emf,
            ModKind::Eml => Engine::Eml,
            ModKind::ShroudForge => Engine::ShroudForge,
            ModKind::Set => Engine::Set,
            ModKind::Greeneye => Engine::Greeneye,
            ModKind::Flame => Engine::Flame,
            ModKind::Shroudtopia => Engine::Shroudtopia,
            ModKind::Enshwick => Engine::Enshwick,
            ModKind::Shroudlink => Engine::Shroudlink,
            ModKind::Ember => Engine::Ember,
            ModKind::Dllmod => Engine::Dllmod,
        })
    }

    /// The library kind a detected item is imported as (None: a kind that is not a mod, e.g. a save or a proxy).
    pub fn of_detect(k: crate::library::DetectKind) -> Option<ModKind> {
        use crate::library::DetectKind as D;
        Some(match k {
            D::Kiln => ModKind::Kiln,
            D::Native | D::BareDll => ModKind::Native,
            D::Plugin => ModKind::Plugin,
            D::Emf => ModKind::Emf,
            D::Eml => ModKind::Eml,
            D::Xhl => ModKind::Xhl,
            D::ShroudForge => ModKind::ShroudForge,
            D::Set => ModKind::Set,
            D::Greeneye => ModKind::Greeneye,
            D::Flame => ModKind::Flame,
            D::Shroudtopia => ModKind::Shroudtopia,
            D::Enshwick => ModKind::Enshwick,
            D::Shroudlink => ModKind::Shroudlink,
            D::Ember => ModKind::Ember,
            D::Dllmod => ModKind::Dllmod,
            _ => return None,
        })
    }

    /// The Library detection kind of this mod kind.
    pub fn detect_kind(self) -> crate::library::DetectKind {
        use crate::library::DetectKind as D;
        match self {
            ModKind::Kiln => D::Kiln,
            ModKind::Native => D::Native,
            ModKind::Plugin => D::Plugin,
            ModKind::Emf => D::Emf,
            ModKind::Eml => D::Eml,
            ModKind::Xhl => D::Xhl,
            ModKind::ShroudForge => D::ShroudForge,
            ModKind::Set => D::Set,
            ModKind::Greeneye => D::Greeneye,
            ModKind::Flame => D::Flame,
            ModKind::Shroudtopia => D::Shroudtopia,
            ModKind::Enshwick => D::Enshwick,
            ModKind::Shroudlink => D::Shroudlink,
            ModKind::Ember => D::Ember,
            ModKind::Dllmod => D::Dllmod,
        }
    }

    /// The name players see for the kind ("Kiln", "EML", "ShroudForge" ...).
    pub fn label(self) -> &'static str {
        match self {
            ModKind::Kiln => "Kiln",
            ModKind::Native => "Native",
            ModKind::Plugin => "Plugin",
            ModKind::Xhl => "XHL (requires XHL-Core)",
            k => k.engine().map(|e| e.name()).unwrap_or("?"),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Dependency {
    pub id: String,
    /// The range text as written ("*" when empty).
    pub range: String,
    pub optional: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Incompatibility {
    pub id: String,
    pub range: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TestsSpec {
    pub auto_run: bool,
    pub timeout_seconds: i32,
    pub filter: Option<String>,
}

/// A Kiln build (port of managed/Kiln.Host/KilnBuild.cs): its version as the runtime bundle names it
/// (`0.2.0-dev+20261106.0f0a3f6`) and, when known, the commit's time (`2026-11-06T12:12:16Z`, the bundle's `created`).
/// A mod's kiln.mod.json has the one it compiled against (`"kilnBuild"`, written by Kiln.Sdk).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KilnBuild {
    pub version: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub created: Option<String>,
    /// The mod API version of the Kiln.Api the mod compiled against (`"kilnBuild": {"api"}`, Kiln.Sdk since the Gate,
    /// 0.2.0-dev.32 round 3): a signal of the mod's generation (gate_generation). None when unknown.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub api: Option<String>,
}

impl KilnBuild {
    /// KilnBuild.From: None when the version is not `semver[+build]`; a created time that is not `yyyy-MM-ddTHH:mm:ssZ` is dropped.
    pub fn from_parts(version: &str, created: Option<&str>) -> Option<KilnBuild> {
        let version = version.trim();
        if version.is_empty() || SemVersion::try_parse(version.split('+').next().unwrap_or("")).is_none() {
            return None;
        }
        let created = created.map(str::trim).filter(|c| is_utc_time(c)).map(str::to_string);
        Some(KilnBuild { version: version.to_string(), created, api: None })
    }

    /// KilnBuild.IsNewerThan: by the semantic version. Two builds of one numbered release (`is_numbered_release`) are the same
    /// Kiln whatever their commit times: a release's runtime and SDK may come from different commits (32.23: a launcher-only
    /// fix and a resumed build). Two builds of one working version (`0.2.0-dev`) order by the commit time when both have one,
    /// else by the day in the build part; two of one day without a time can't be told apart: not newer.
    pub fn is_newer_than(&self, other: &KilnBuild) -> bool {
        let (a, ad) = split_build(&self.version);
        let (b, bd) = split_build(&other.version);
        let (Some(a), Some(b)) = (a, b) else { return false };
        match a.compare(&b) {
            std::cmp::Ordering::Greater => return true,
            std::cmp::Ordering::Less => return false,
            std::cmp::Ordering::Equal => {}
        }
        if is_numbered_release(&a) {
            return false;
        }
        if let (Some(x), Some(y)) = (&self.created, &other.created) {
            return x > y;
        }
        ad.len() == 8 && bd.len() == 8 && ad > bd
    }
}

/// `yyyy-MM-ddTHH:mm:ssZ`
fn is_utc_time(s: &str) -> bool {
    let b = s.as_bytes();
    b.len() == 20
        && b.iter().enumerate().all(|(i, &c)| match i {
            4 | 7 => c == b'-',
            10 => c == b'T',
            13 | 16 => c == b':',
            19 => c == b'Z',
            _ => c.is_ascii_digit(),
        })
}

/// A numbered release's version (tools/release/version.sh: `X.Y.Z`, `X.Y.Z-dev.N`, quick fix `X.Y.Z-dev.N.M`): no pre-release
/// part, or one that ends in a number. VERSION's working version (`0.2.0-dev`, what local builds stamp) and `0.0.0-unknown`
/// are not. Same rule as KilnBuild.cs IsNumberedRelease.
fn is_numbered_release(v: &SemVersion) -> bool {
    v.pre.last().is_none_or(|p| !p.is_empty() && p.bytes().all(|c| c.is_ascii_digit()))
}

/// "0.2.0-dev+20261106.0f0a3f6" -> (0.2.0-dev, "20261106")
fn split_build(text: &str) -> (Option<SemVersion>, String) {
    let (core, build) = text.split_once('+').unwrap_or((text, ""));
    let day = build.split('.').next().unwrap_or("");
    let day = if day.len() == 8 && day.bytes().all(|c| c.is_ascii_digit()) { day.to_string() } else { String::new() };
    (SemVersion::try_parse(core), day)
}

/// Which releases of a GitHub repository count (`updates.channel`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum UpdateChannel {
    /// Releases that are neither marked pre-release nor carry a pre-release version.
    #[default]
    Stable,
    /// Stable and pre-release versions.
    Prerelease,
}

impl UpdateChannel {
    pub fn as_str(self) -> &'static str {
        match self {
            UpdateChannel::Stable => "stable",
            UpdateChannel::Prerelease => "prerelease",
        }
    }
}

fn default_tag_pattern() -> String {
    DEFAULT_TAG_PATTERN.to_string()
}

/// The tag pattern of a GitHub source that gives none.
pub const DEFAULT_TAG_PATTERN: &str = "v{version}";
/// Enshrouded's game id on Nexus Mods: the only one a Nexus source may name.
pub const NEXUS_GAME_ID: u32 = 5811;

/// Manifest `"updates"` (kiln.mod.json and native.json): where new versions of the mod are published. A tagged union
/// by `provider`; each provider has its own closed set of properties. The same shape in JSON.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "provider", rename_all = "lowercase")]
pub enum UpdatesSpec {
    /// Releases of a public GitHub repository.
    #[serde(rename_all = "camelCase")]
    Github {
        /// `owner/repo` ([`crate::publish::config::is_repository`]).
        repository: String,
        /// The release tag with exactly one `{version}` ([`crate::publish::config::is_tag_pattern`]).
        #[serde(default = "default_tag_pattern")]
        tag_pattern: String,
        /// The zip's file name in a release, with `{version}` at most once ([`is_asset_template`]). None: the name the
        /// release's `kiln-release.json` gives.
        #[serde(default, skip_serializing_if = "Option::is_none")]
        asset: Option<String>,
        #[serde(default)]
        channel: UpdateChannel,
    },
    /// One file of a mod page on Nexus Mods.
    #[serde(rename_all = "camelCase")]
    Nexus {
        /// Always [`NEXUS_GAME_ID`].
        game_id: u32,
        /// The page's number in the game (`.../enshrouded/mods/<modId>`).
        mod_id: u64,
        /// The global id of the file (the chain of its versions), never the id of one version.
        file_chain_id: String,
    },
}

/// The file-name template of `updates.asset`: 1 to 200 characters of `A-Z a-z 0-9 . _ -` with `{version}` at most
/// once; no other brace, no `..`, not `.`. The name it expands to is checked again ([`expand_asset`]).
pub fn is_asset_template(s: &str) -> bool {
    let (pre, post) = s.split_once("{version}").unwrap_or((s, ""));
    let part = |p: &str| p.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'_' | b'-'));
    !s.is_empty() && s.len() <= 200 && s != "." && !s.contains("..") && part(pre) && part(post)
}

/// The asset name a template stands for with a tag's version (the version as the tag spells it); None when the
/// result is not a plain file name of 1 to 200 characters ([`crate::release_binding::is_asset_name`]).
pub fn expand_asset(template: &str, version: &str) -> Option<String> {
    if !is_asset_template(template) {
        return None;
    }
    let name = template.replacen("{version}", version, 1);
    crate::release_binding::is_asset_name(&name).then_some(name)
}

/// A JSON number token that is a whole number from 1 to 999999999 (no sign, fraction, exponent or leading zero).
fn small_positive(n: &Node) -> Option<u64> {
    let t = n.as_number()?;
    if t.is_empty() || t.len() > 9 || t.starts_with('0') || !t.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    t.parse().ok()
}

/// The longest `"icon"` path, in characters (Manifest.MaxIconPath).
pub const MAX_ICON_PATH: usize = 200;

/// The warning for an `"icon"` that is not read.
pub fn icon_warning(why: &str) -> String {
    format!("\"icon\" is not read, so Kiln shows the default emblem for this mod (the mod loads): {why}")
}

/// `"icon"` as both manifest readers take it (Manifest.cs ParseIcon has the same rules, order and texts; the cases are
/// schema/fixtures/manifest/icon-*.json). Absent or null: no icon, no finding. A value that breaks a rule gives no icon
/// and the reason: the caller warns and goes on, a manifest is never refused for it.
pub fn parse_icon(root: &Node) -> (Option<String>, Option<String>) {
    let Some(v) = root.get("icon").filter(|n| !n.is_null()) else { return (None, None) };
    let Some(path) = v.as_str() else { return (None, Some("it must be a string, the path of a PNG in the mod folder".into())) };
    match icon_path_rule(path) {
        Ok(()) => (Some(path.to_string()), None),
        Err(why) => (None, Some(why)),
    }
}

/// The rule of [`parse_icon`] over one path: `/` between names that start with a letter, digit, `_` or `-` and hold only
/// those and `.` (no `..`, no hidden file, no drive or root), 1 to [`MAX_ICON_PATH`] characters, ending in `.png`.
pub fn icon_path_rule(path: &str) -> std::result::Result<(), String> {
    let chars = path.encode_utf16().count();  // .NET counts UTF-16 units
    if chars == 0 || chars > MAX_ICON_PATH {
        return Err(format!("it must be 1 to {MAX_ICON_PATH} characters"));
    }
    let name_ok = |n: &str| {
        n.as_bytes().first().is_some_and(|c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-'))
            && n.bytes().all(|c| c.is_ascii_alphanumeric() || matches!(c, b'.' | b'_' | b'-'))
    };
    if !path.split('/').all(name_ok) {
        return Err(format!(
            "'{path}' is not a path in the mod folder such as icon.png or icons/mod.png ('/' between names of letters, digits, '.', '_' and '-'; no name starts with '.')"
        ));
    }
    if !path.to_ascii_lowercase().ends_with(".png") {
        return Err(format!("'{path}' must name a .png file"));
    }
    Ok(())
}

/// What a mod says it changes when players join (`"joinEffects"`, 0.2.0-dev.32.27): the codes of `changes` it names and
/// its own words for what it does, by language. Declared by the author; kiln_manage::server::effects reads it before its
/// short list of known mods, and the launcher's server Mods page and pack-on-server asks show it.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct JoinEffects {
    /// The known codes ([`JOIN_EFFECT_CODES`]) in the order written, each once.
    pub changes: Vec<String>,
    /// Language tag as written (`en`, `de`, `pt-BR`) -> text. A plain-text `"description"` is `{"en": text}`; a map always has
    /// `en`, the text shown where a language has none. Empty when `"description"` is absent or not read.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub description: BTreeMap<String, String>,
}

/// What `"joinEffects"."changes"` may name: `characters` (it changes the characters of players who join) and `world` (it
/// changes the world when players join). A code this Kiln does not know is left out with a warning.
pub const JOIN_EFFECT_CODES: [&str; 2] = ["characters", "world"];
/// The longest text of `"joinEffects"."description"`, in characters (UTF-16 units, as .NET counts them).
pub const MAX_JOIN_TEXT: usize = 1000;
/// The most languages `"joinEffects"."description"` may hold.
pub const MAX_JOIN_LANGUAGES: usize = 40;

/// The warning for a `"joinEffects"` that is not read.
pub fn join_effects_warning(why: &str) -> String {
    format!("\"joinEffects\" is not read, so Kiln does not know this mod changes anything when players join (the mod loads): {why}")
}

/// The warning for a `"joinEffects"."changes"` that names a code this Kiln does not know (the others are read).
pub const JOIN_CODE_WARNING: &str = "\"joinEffects\".\"changes\" has a value that is not one of characters, world (ignored)";

/// The warning for a `"joinEffects"."description"` that is not read (the mod still declares what it changes).
pub const JOIN_DESCRIPTION_WARNING: &str = "\"joinEffects\".\"description\" is not read, so Kiln says only that the mod changes something when players join (the mod loads): it must be a text of 1 to 1000 characters with no control or text-direction characters, or an object of language tag (en, de, pt-BR) to such a text with an \"en\" text";

fn blank(s: &str) -> bool {
    s.chars().all(|c| matches!(c, ' ' | '\t' | '\r' | '\n'))
}

/// A language tag of `"joinEffects"."description"`: 2 or 3 letters, then `-` and 2 to 8 letters or digits, repeated.
pub fn is_language_tag(tag: &str) -> bool {
    let mut parts = tag.split('-');
    let first = parts.next().unwrap_or("");
    (2..=3).contains(&first.len()) && first.bytes().all(|b| b.is_ascii_alphabetic())
        && parts.all(|p| (2..=8).contains(&p.len()) && p.bytes().all(|b| b.is_ascii_alphanumeric()))
}

/// A character `"joinEffects"."description"` may not hold (Manifest.cs IsJoinTextBad has the same set): a control character
/// other than tab and line breaks, a text-direction embedding, override or isolate (U+202A-202E, U+2066-2069: they would
/// turn the launcher's own words around them), and U+FFFD (where the file's text is broken: half a surrogate pair,
/// which Kiln.Host does not read as text at all, or bytes that are not UTF-8).
pub fn is_join_text_bad(c: char) -> bool {
    matches!(c, '\u{0}'..='\u{8}' | '\u{b}' | '\u{c}' | '\u{e}'..='\u{1f}' | '\u{7f}'..='\u{9f}' | '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}' | '\u{fffd}')
}

fn join_text_ok(s: &str) -> bool {
    !blank(s) && s.encode_utf16().count() <= MAX_JOIN_TEXT && !s.chars().any(is_join_text_bad)
}

/// `"joinEffects"."description"`: a text (the English one) or an object of language tag to text with an `en`. Absent or
/// null: no text. Err: one that is not read (a map is read whole or not at all).
fn join_description(v: &Node) -> std::result::Result<BTreeMap<String, String>, ()> {
    let Some(d) = v.get("description").filter(|n| !n.is_null()) else { return Ok(BTreeMap::new()) };
    if let Some(text) = d.as_str() {
        return if join_text_ok(text) { Ok(BTreeMap::from([("en".to_string(), text.to_string())])) } else { Err(()) };
    }
    if !d.is_object() || d.members().len() > MAX_JOIN_LANGUAGES {
        return Err(());
    }
    let mut map = BTreeMap::new();
    for m in d.members() {
        match m.value.as_str() {
            Some(text) if is_language_tag(&m.key) && join_text_ok(text) => { map.insert(m.key.clone(), text.to_string()); }
            _ => return Err(()),
        }
    }
    if map.contains_key("en") { Ok(map) } else { Err(()) }
}

/// `"joinEffects"` as both manifest readers take it (Manifest.cs ParseJoinEffects has the same rules, order and texts; the
/// cases are schema/fixtures/manifest/join-effects-*.json). Absent or null: none, no finding. Anything that is not an
/// object with a `changes` list that names a known code: not read, and the reason. Never a reason to refuse a mod.
pub fn parse_join_effects(root: &Node) -> (Option<JoinEffects>, Vec<String>) {
    let Some(v) = root.get("joinEffects").filter(|n| !n.is_null()) else { return (None, Vec::new()) };
    if !v.is_object() {
        return (None, vec![join_effects_warning("it must be an object such as {\"changes\": [\"characters\"], \"description\": \"what it does\"}")]);
    }
    let mut changes: Vec<String> = Vec::new();
    let mut unknown = false;
    for e in v.get("changes").map(Node::elements).unwrap_or_default() {
        match e.node.as_str().filter(|c| JOIN_EFFECT_CODES.contains(c)) {
            Some(code) if !changes.iter().any(|c| c == code) => changes.push(code.to_string()),
            Some(_) => {}
            None => unknown = true,
        }
    }
    if changes.is_empty() {
        return (None, vec![join_effects_warning("\"changes\" must be a list with at least one of characters, world")]);
    }
    let mut warnings = Vec::new();
    if unknown {
        warnings.push(JOIN_CODE_WARNING.to_string());
    }
    let description = join_description(v).unwrap_or_else(|()| {
        warnings.push(JOIN_DESCRIPTION_WARNING.to_string());
        BTreeMap::new()
    });
    (Some(JoinEffects { changes, description }), warnings)
}

/// One version's notes from the mod's `"changelog"` (since 0.2.0-dev.32.28): the version normalized (`1.2` is `1.2.0`, the same text
/// as `parsedVersion`), the release day as written (`yyyy-MM-dd`) and the plain-text notes as written. Kiln.Ui's What's new shows it
/// and `ModInfo.Changelog` hands it to mods; it never decides whether a mod loads.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ChangelogEntry {
    pub version: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub date: Option<String>,
    pub notes: Vec<String>,
}

/// The most entries `"changelog"` may hold (the newest are kept).
pub const MAX_CHANGELOG_ENTRIES: usize = 64;
/// The most notes one `"changelog"` entry may hold.
pub const MAX_CHANGELOG_NOTES: usize = 30;
/// The longest note of a `"changelog"` entry, in characters (UTF-16 units, as .NET counts them).
pub const MAX_CHANGELOG_NOTE_LENGTH: usize = 500;
/// The most characters (UTF-16 units) all notes of all kept `"changelog"` entries may hold together.
pub const MAX_CHANGELOG_TOTAL: usize = 32768;

/// The warning for a `"changelog"` that is not read (Manifest.cs ChangelogWarning has the same text).
pub fn changelog_warning(why: &str) -> String {
    format!("\"changelog\" is not read, so Kiln shows no notes for this mod's updates (the mod loads): {why}")
}

/// The warning for the `n`th entry (1-based, as written) of `"changelog"` that is not read.
pub fn changelog_entry_warning(n: usize, why: &str) -> String {
    format!("\"changelog\" entry {n} is not read (the other entries are): {why}")
}

/// The warning for a `"changelog"` over its limits: only the newest entries are read.
pub const CHANGELOG_LIMIT_WARNING: &str = "\"changelog\" has more than 64 entries or more than 32768 characters of notes: only the newest are read";

const CHANGELOG_NOTES_RULE: &str = "'notes' must be a list of 1 to 30 texts of 1 to 500 characters with no control or text-direction characters";

/// A day as `"changelog"` entries hold it: `yyyy-MM-dd` with ASCII digits, a real calendar day from year 0001 on.
fn is_changelog_day(d: &str) -> bool {
    let b = d.as_bytes();
    b.len() == 10
        && b.iter().enumerate().all(|(i, &c)| if matches!(i, 4 | 7) { c == b'-' } else { c.is_ascii_digit() })
        && !d.starts_with("0000-")
        && {
            let stamp = format!("{d}T00:00:00Z");
            crate::util::parse_rfc3339(&stamp).is_some_and(|s| crate::util::rfc3339(s) == stamp)
        }
}

fn changelog_note_ok(s: &str) -> bool {
    !blank(s) && s.encode_utf16().count() <= MAX_CHANGELOG_NOTE_LENGTH && !s.chars().any(is_join_text_bad)
}

/// One element of `"changelog"`: the entry (with its version) when it is read, else the first rule it breaks.
fn changelog_entry(e: &Node, mod_version: &SemVersion, kept: &[(SemVersion, ChangelogEntry)]) -> std::result::Result<(SemVersion, ChangelogEntry), String> {
    if !e.is_object() {
        return Err("it must be an object with \"version\" and \"notes\"".into());
    }
    let Some(version) = e.get("version").and_then(Node::as_str).and_then(SemVersion::try_parse) else {
        return Err("'version' must be a semantic version such as 1.2.0".into());
    };
    if version.compare(mod_version) == std::cmp::Ordering::Greater {
        return Err(format!("'version' {version} is newer than the mod's version {mod_version}"));
    }
    let date = match e.get("date").filter(|n| !n.is_null()) {
        None => None,
        Some(n) => match n.as_str().filter(|d| is_changelog_day(d)) {
            Some(d) => Some(d.to_string()),
            None => return Err("'date' must be a day such as 2026-12-07".into()),
        },
    };
    let Some(items) = e.get("notes").filter(|n| n.is_array()).map(Node::elements).filter(|i| (1..=MAX_CHANGELOG_NOTES).contains(&i.len())) else {
        return Err(CHANGELOG_NOTES_RULE.into());
    };
    let mut notes = Vec::with_capacity(items.len());
    for item in items {
        match item.node.as_str().filter(|s| changelog_note_ok(s)) {
            Some(note) => notes.push(note.to_string()),
            None => return Err(CHANGELOG_NOTES_RULE.into()),
        }
    }
    if kept.iter().any(|(k, _)| k.compare(&version) == std::cmp::Ordering::Equal) {
        return Err(format!("'version' {version} is listed twice"));
    }
    let text = version.to_string();
    Ok((version, ChangelogEntry { version: text, date, notes }))
}

/// `"changelog"` as both manifest readers take it (Manifest.cs ParseChangelog has the same rules, order and texts; the cases are
/// schema/fixtures/manifest/changelog*.json). A list of `{"version", "date", "notes"}` entries: each element is checked in the
/// order written and the first rule it breaks drops that element alone, with one warning (the others are still read);
/// `mod_version` is the manifest's own version, which no entry may exceed. The kept entries are sorted newest first and cut to
/// [`MAX_CHANGELOG_ENTRIES`] entries and [`MAX_CHANGELOG_TOTAL`] characters of notes (the newest stay). Absent or null: none,
/// no finding. Anything that is not a list: none and the warning. Never a reason to refuse a mod.
pub fn parse_changelog(root: &Node, mod_version: &SemVersion) -> (Vec<ChangelogEntry>, Vec<String>) {
    let Some(v) = root.get("changelog").filter(|n| !n.is_null()) else { return (Vec::new(), Vec::new()) };
    if !v.is_array() {
        return (Vec::new(), vec![changelog_warning("it must be a list of entries such as {\"version\": \"1.2.0\", \"notes\": [\"what changed\"]}")]);
    }
    let mut warnings = Vec::new();
    let mut kept: Vec<(SemVersion, ChangelogEntry)> = Vec::new();
    for (i, e) in v.elements().iter().enumerate() {
        match changelog_entry(&e.node, mod_version, &kept) {
            Ok(entry) => kept.push(entry),
            Err(why) => warnings.push(changelog_entry_warning(i + 1, &why)),
        }
    }
    kept.sort_by(|a, b| b.0.compare(&a.0));
    let mut result = Vec::new();
    let mut total = 0usize;
    for (_, entry) in kept {
        let size: usize = entry.notes.iter().map(|n| n.encode_utf16().count()).sum();
        if result.len() >= MAX_CHANGELOG_ENTRIES || total + size > MAX_CHANGELOG_TOTAL {
            warnings.push(CHANGELOG_LIMIT_WARNING.to_string());
            break;
        }
        result.push(entry);
        total += size;
    }
    (result, warnings)
}

/// `"updates"` as both manifest readers take it (Manifest.cs ParseUpdates has the same rules, order and texts; the
/// cases are schema/fixtures/manifest/updates-*.json). Absent or null: no source, no finding. A value that breaks a
/// rule gives no source and the reason: the caller warns and goes on, a manifest is never refused for it.
pub fn parse_updates(root: &Node) -> (Option<UpdatesSpec>, Option<String>) {
    let Some(v) = root.get("updates").filter(|n| !n.is_null()) else { return (None, None) };
    match updates_of(v) {
        Ok(spec) => (Some(spec), None),
        Err(why) => (None, Some(why)),
    }
}

/// The warning for an `"updates"` that is not read.
pub fn updates_warning(why: &str) -> String {
    format!("\"updates\" is not read, so Kiln cannot look for new versions of this mod (the mod loads): {why}")
}

fn updates_of(v: &Node) -> std::result::Result<UpdatesSpec, String> {
    if !v.is_object() {
        return Err("it must be an object".into());
    }
    let present = |key: &str| v.get(key).filter(|n| !n.is_null());
    let Some(provider) = present("provider").and_then(Node::as_str) else {
        return Err("'provider' must be github or nexus".into());
    };
    let only = |known: &[&str]| match v.members().iter().find(|m| !known.contains(&m.key.as_str())) {
        Some(m) => Err(format!("'{}' is not a property of provider {provider}", m.key)),
        None => Ok(()),
    };
    match provider {
        "github" => {
            only(&["provider", "repository", "tagPattern", "asset", "channel"])?;
            let repository = present("repository").and_then(Node::as_str).filter(|s| crate::publish::config::is_repository(s))
                .ok_or("'repository' must be owner/repo")?;
            let tag_pattern = match present("tagPattern") {
                None => DEFAULT_TAG_PATTERN,
                Some(n) => n.as_str().filter(|s| crate::publish::config::is_tag_pattern(s))
                    .ok_or("'tagPattern' must hold {version} exactly once, such as v{version}")?,
            };
            let asset = match present("asset") {
                None => None,
                Some(n) => Some(n.as_str().filter(|s| is_asset_template(s))
                    .ok_or("'asset' must be a file name with {version} at most once, such as my-mod-{version}.zip")?),
            };
            let channel = match present("channel").map(|n| n.as_str()) {
                None | Some(Some("stable")) => UpdateChannel::Stable,
                Some(Some("prerelease")) => UpdateChannel::Prerelease,
                Some(_) => return Err("'channel' must be stable or prerelease".into()),
            };
            Ok(UpdatesSpec::Github { repository: repository.to_string(), tag_pattern: tag_pattern.to_string(), asset: asset.map(str::to_string), channel })
        }
        "nexus" => {
            only(&["provider", "gameId", "modId", "fileChainId"])?;
            if present("gameId").and_then(Node::as_number) != Some("5811") {
                return Err("'gameId' must be 5811 (Enshrouded on Nexus Mods)".into());
            }
            let mod_id = present("modId").and_then(small_positive).ok_or("'modId' must be the number of the mod's page on Nexus Mods")?;
            let chain = present("fileChainId").and_then(Node::as_str)
                .filter(|s| !s.is_empty() && s.len() <= 32 && s.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-')))
                .ok_or("'fileChainId' must be the id of the file on Nexus Mods (the file, not one version of it)")?;
            Ok(UpdatesSpec::Nexus { game_id: NEXUS_GAME_ID, mod_id, file_chain_id: chain.to_string() })
        }
        other => Err(format!("provider '{other}' is not known to this Kiln (github, nexus)")),
    }
}

/// A parsed, validated kiln.mod.json: the fields of schema/fixtures/manifest "expect.manifest".
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KilnManifest {
    pub id: String,
    pub name: String,
    pub version: String,
    /// The version normalized by SemVer (1.2 -> 1.2.0).
    pub parsed_version: String,
    pub api_version: String,
    /// The mod's assembly; empty for a mod of data only (no `entryAssembly`).
    pub entry_assembly: String,
    pub entry_type: Option<String>,
    pub side: Side,
    pub clients: Clients,
    pub authors: Vec<String>,
    pub description: String,
    pub license: Option<String>,
    pub url: Option<String>,
    pub dependencies: Vec<Dependency>,
    pub load_before: Vec<String>,
    pub load_after: Vec<String>,
    pub incompatible: Vec<Incompatibility>,
    pub features: Vec<String>,
    pub exports: Vec<String>,
    pub advanced: bool,
    /// `"steamMessages": true`: the mod opens its own Steam peer message leases (Kiln.Network's SteamMessages, since
    /// 0.2.0-dev.30.3); Kiln.Host admits the native owner it makes for the mod to kiln.net's leases.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub steam_messages: bool,
    /// `"views": "advanced"` (0.2.0-dev.32): the mod reads only advanced registry views, so the start prepares no registry
    /// values for it (Kiln.Host's order says so); `"prepare"`, the default, is false.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub views_advanced: bool,
    pub tests: Option<TestsSpec>,
    /// The Kiln build the mod was compiled against (`"kilnBuild"`); None when unknown.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kiln_build: Option<KilnBuild>,
    /// `"built"` (0.2.0-dev.32.17): the UTC time Kiln.Sdk built the mod (`2026-12-01T08:25:00Z`); None when absent or not
    /// a UTC time (a warning says why). Artifact metadata only: it does not declare game compatibility
    /// or decide whether the mod loads.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub built: Option<String>,
    /// `"boot": true` or `"boot": "required"`: the mod runs in Mod.OnBoot's definition phase (kiln.boot reads it the
    /// same way: native/core/src/services/boot_service.cpp manifest_boot); anything else is no boot mod.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub boot: bool,
    /// Where the author publishes new versions (`"updates"`); None when absent or not readable (a warning says why).
    /// It never decides whether the mod loads: only the launcher and `kiln updates check` read it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub updates: Option<UpdatesSpec>,
    /// `"icon"` as written: the mod's icon, a PNG path relative to the mod folder (`icon.png`, `icons/mod.png`;
    /// [`parse_icon`]). None when absent or not readable (a warning says why): the menus and the launcher then show the
    /// default emblem of the mod's engine (crate::mod_icons). Never decides whether the mod loads.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub icon: Option<String>,
    /// `"joinEffects"` (0.2.0-dev.32.27): what the mod says it changes when players join ([`JoinEffects`]); None when absent
    /// or not readable (a warning says why). Never decides whether the mod loads: the launcher's server Mods page and
    /// pack-on-server asks read it (kiln_manage::server::effects).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub join_effects: Option<JoinEffects>,
    /// `"changelog"` (since 0.2.0-dev.32.28): the mod's own notes per version, newest first ([`parse_changelog`]); empty when
    /// absent or not readable (a warning says why). Never decides whether the mod loads: Kiln.Ui's What's new reads it
    /// (Manifest.cs, ModInfo.Changelog).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub changelog: Vec<ChangelogEntry>,
    /// Non-fatal findings (unknown keys), same texts as Manifest.cs.
    pub warnings: Vec<String>,
}

/// The manifest id rule (Manifest.IdPattern). Like .NET's `$`, the pattern also matches before a final "\n".
pub const ID_PATTERN: &str = "^[a-z0-9][a-z0-9._-]{0,63}$";
/// The dependency id that is not a mod: the native core's version.
pub const KILN_ID: &str = "kiln";
const RESERVED: [&str; 6] = ["kiln", "kiln.api", "game", "enshrouded", "native", "permissions"];
/// Manifest.NativeNamespacePrefix: kiln.mod-values gives every native owner "native." plus a hash of its name as its
/// namespace, and a mod's manifest id is its namespace, so ids starting with it are refused.
const NATIVE_NAMESPACE_PREFIX: &str = "native.";
const KNOWN: [&str; 35] = [
    "$schema", "id", "name", "version", "authors", "author", "description", "license", "url", "apiVersion", "side",
    "clients", "dependencies", "loadBefore", "loadAfter", "incompatible", "features", "entryAssembly", "entryType", "exports",
    "advanced", "native", "tests", "kilnBuild", "writes", "boot", "updates", "steamMessages", "systems", "gate", "views", "icon",
    "built", "joinEffects", "changelog",
];

/// The warning for a `"built"` that is not a UTC time (Manifest.cs has the same text); the mod loads.
pub const BUILT_WARNING: &str = "built must be the UTC time Kiln.Sdk built the mod (yyyy-MM-ddTHH:mm:ssZ) (ignored)";

fn id_rule(s: &str) -> bool {
    let b = s.as_bytes();
    !b.is_empty()
        && b.len() <= 64
        && (b[0].is_ascii_lowercase() || b[0].is_ascii_digit())
        && b[1..].iter().all(|&c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'.' || c == b'_' || c == b'-')
}

/// `Manifest.IdPattern.IsMatch`: the id rule of every mod kind. A final "\n" is tolerated, as .NET's `$` does.
pub fn is_mod_id(s: &str) -> bool {
    id_rule(s.strip_suffix('\n').unwrap_or(s))
}

fn bad(message: impl std::fmt::Display) -> Error {
    Error::new(ErrorCode::Schema, format!("{KILN_MANIFEST}: {message}"))
}

fn ends_with_ci(s: &str, suffix: &str) -> bool {
    s.len() >= suffix.len() && s.is_char_boundary(s.len() - suffix.len()) && s[s.len() - suffix.len()..].eq_ignore_ascii_case(suffix)
}

/// Manifest.IsDllName: a `.dll` file name directly in the mod folder.
fn is_dll_name(s: &str) -> bool {
    ends_with_ci(s, ".dll") && s.len() > 4 && !s.contains(['/', '\\', ':']) && s != ".."
}

/// Manifest.Str: absent or null -> None; any other non-string -> error.
fn str_of(root: &Node, key: &str) -> Result<Option<String>> {
    match root.get(key) {
        None => Ok(None),
        Some(n) if n.is_null() => Ok(None),
        Some(n) => n.as_str().map(|s| Some(s.to_string())).ok_or_else(|| bad(format!("'{key}' must be a string"))),
    }
}

/// Manifest.Strings.
fn strings(root: &Node, key: &str, allow_single: bool) -> Result<Vec<String>> {
    let Some(v) = root.get(key).filter(|n| !n.is_null()) else { return Ok(Vec::new()) };
    if allow_single && let Some(s) = v.as_str() {
        return Ok(vec![s.to_string()]);
    }
    if !v.is_array() {
        return Err(bad(format!("'{key}' must be an array of strings")));
    }
    let mut list = Vec::new();
    for e in v.elements() {
        match e.node.as_str() {
            Some(s) if !s.trim().is_empty() => list.push(s.to_string()),
            _ => return Err(bad(format!("'{key}' must be an array of non-empty strings"))),
        }
    }
    Ok(list)
}

fn ids(root: &Node, key: &str) -> Result<Vec<String>> {
    let ids = strings(root, key, false)?;
    if let Some(x) = ids.iter().find(|x| !is_mod_id(x)) {
        return Err(bad(format!("{key}: '{x}' is not a valid mod id")));
    }
    Ok(ids)
}

fn range(owner: &str, text: &str) -> Result<VersionRange> {
    VersionRange::try_parse(text).map_err(|e| bad(format!("{owner}: {e}")))
}

fn parse_dependencies(root: &Node, self_id: &str) -> Result<Vec<Dependency>> {
    let mut list: Vec<Dependency> = Vec::new();
    let Some(v) = root.get("dependencies").filter(|n| !n.is_null()) else { return Ok(list) };
    let add = |list: &mut Vec<Dependency>, id: &str, spec: &Node| -> Result<()> {
        if id != KILN_ID && !is_mod_id(id) {
            return Err(bad(format!("dependencies: '{id}' is not a valid mod id")));
        }
        if id == self_id {
            return Err(bad("a mod cannot depend on itself"));
        }
        if list.iter().any(|d| d.id == id) {
            return Err(bad(format!("dependencies: '{id}' is listed twice")));
        }
        let (text, optional) = match &spec.value {
            JValue::String(s) => (s.clone(), false),
            JValue::Object(_) => {
                let text = spec.get("version").and_then(Node::as_str).unwrap_or("*").to_string();
                let optional = match spec.get("optional") {
                    None => false,
                    Some(o) => o.as_bool().ok_or_else(|| bad(format!("dependencies.{id}.optional must be true or false")))?,
                };
                (text, optional)
            }
            _ => return Err(bad(format!("dependencies.{id} must be a version range string or an object"))),
        };
        let trimmed = text.trim();
        let range_text = if trimmed.is_empty() { "*".to_string() } else { trimmed.to_string() };
        range(&format!("dependency '{id}'"), &text)?;
        list.push(Dependency { id: id.to_string(), range: range_text, optional });
        Ok(())
    };
    match &v.value {
        JValue::Object(members) => {
            for m in members {
                add(&mut list, &m.key, &m.value)?;
            }
        }
        JValue::Array(items) => {
            for e in items {
                let id = e.node.is_object().then(|| e.node.get("id")).flatten().and_then(Node::as_str);
                let Some(id) = id else {
                    return Err(bad("dependencies: each entry needs a string 'id'"));
                };
                add(&mut list, id, &e.node)?;
            }
        }
        _ => return Err(bad("dependencies must be an object (id -> range) or an array")),
    }
    Ok(list)
}

fn parse_incompatible(root: &Node, self_id: &str) -> Result<Vec<Incompatibility>> {
    let mut list = Vec::new();
    let Some(v) = root.get("incompatible").filter(|n| !n.is_null()) else { return Ok(list) };
    let add = |list: &mut Vec<Incompatibility>, id: &str, text: &str| -> Result<()> {
        if !is_mod_id(id) {
            return Err(bad(format!("incompatible: '{id}' is not a valid mod id")));
        }
        if id == self_id {
            return Err(bad("a mod cannot be incompatible with itself"));
        }
        range(&format!("incompatible '{id}'"), text)?;
        list.push(Incompatibility { id: id.to_string(), range: text.to_string() });
        Ok(())
    };
    match &v.value {
        JValue::Array(items) => {
            for e in items {
                let id = e.node.as_str().ok_or_else(|| bad("incompatible: entries must be mod ids"))?;
                add(&mut list, id, "*")?;
            }
        }
        JValue::Object(members) => {
            for m in members {
                let text = m.value.as_str().ok_or_else(|| bad(format!("incompatible.{} must be a range", m.key)))?;
                add(&mut list, &m.key, text)?;
            }
        }
        _ => return Err(bad("incompatible must be an array of ids or an object (id -> range)")),
    }
    Ok(list)
}

/// JsonElement.GetInt32: an integer token that fits.
fn get_int32(n: &Node) -> Option<i32> {
    let t = n.as_number()?;
    let digits = t.strip_prefix('-').unwrap_or(t);
    if digits.is_empty() || !digits.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    t.parse().ok()
}

fn parse_tests(root: &Node) -> Result<Option<TestsSpec>> {
    let Some(v) = root.get("tests").filter(|n| !n.is_null()) else { return Ok(None) };
    if let Some(b) = v.as_bool() {
        return Ok(Some(TestsSpec { auto_run: b, timeout_seconds: 0, filter: None }));
    }
    if !v.is_object() {
        return Err(bad("tests must be true/false or an object"));
    }
    let auto_run = v.get("autoRun").and_then(Node::as_bool) == Some(true);
    let timeout_seconds = match v.get("timeoutSeconds") {
        Some(t) if t.as_number().is_some() => {
            get_int32(t).ok_or_else(|| bad("tests.timeoutSeconds must be a whole number (32-bit)"))?
        }
        _ => 0,
    };
    if timeout_seconds < 0 {
        return Err(bad("tests.timeoutSeconds must be >= 0"));
    }
    let filter = v.get("filter").and_then(Node::as_str).map(str::to_string);
    Ok(Some(TestsSpec { auto_run, timeout_seconds, filter }))
}

/// Parses and validates a kiln.mod.json; errors carry Manifest.cs's message ("kiln.mod.json: ..."). Syntax errors
/// have code Parse ("kiln.mod.json: not valid JSON (...)"), rule violations code Schema.
pub fn parse_kiln(text: &str) -> Result<KilnManifest> {
    let root = jsonc::parse_tree(text)
        .map_err(|e| Error::new(ErrorCode::Parse, format!("{KILN_MANIFEST}: not valid JSON ({e})")))?;
    if !root.is_object() {
        return Err(bad("the file must contain one JSON object"));
    }
    let mut warnings: Vec<String> = root
        .members()
        .iter()
        .filter(|m| !KNOWN.contains(&m.key.as_str()))
        .map(|m| format!("unknown key '{}' (ignored)", m.key))
        .collect();

    let id = str_of(&root, "id")?.ok_or_else(|| bad("'id' is required"))?;
    if !is_mod_id(&id) {
        return Err(bad(format!("id '{id}' must match {ID_PATTERN}")));
    }
    if RESERVED.contains(&id.as_str()) {
        return Err(bad(format!("id '{id}' is reserved")));
    }
    if id.starts_with(NATIVE_NAMESPACE_PREFIX) {
        return Err(bad(format!("id '{id}' is reserved: an id that starts with \"{NATIVE_NAMESPACE_PREFIX}\" is a native owner's mod-values namespace")));
    }
    let version = str_of(&root, "version")?.ok_or_else(|| bad("'version' is required"))?;
    let parsed = SemVersion::try_parse(&version)
        .ok_or_else(|| bad(format!("version '{version}' is not a semantic version (e.g. 1.2.0)")))?;
    let api = str_of(&root, "apiVersion")?
        .ok_or_else(|| bad("'apiVersion' is required (the Kiln API version the mod was built for, e.g. \"0.2\")"))?;
    if SemVersion::try_parse(&api).is_none() {
        VersionRange::try_parse(&api).map_err(|e| bad(format!("apiVersion: {e}")))?;
    }
    // No entryAssembly: a mod of data only (content packs, assets). Kiln.Host loads it with nothing to run.
    let entry = str_of(&root, "entryAssembly")?;
    if let Some(entry) = &entry
        && !is_dll_name(entry)
    {
        return Err(bad(format!("entryAssembly '{entry}' must be a .dll file name in the mod folder")));
    }
    let side = match str_of(&root, "side")?.as_deref().unwrap_or("server") {
        "server" => Side::Server,
        "client" => Side::Client,
        "both" => Side::Both,
        s => return Err(bad(format!("side '{s}' must be server, client or both"))),
    };
    let clients = match str_of(&root, "clients")?.as_deref() {
        None => Clients::default_for(side),
        Some("none") => Clients::None,
        Some("kiln") => Clients::Kiln,
        Some("mod") => Clients::Mod,
        Some(c) => return Err(bad(format!("clients '{c}' must be none, kiln or mod"))),
    };
    let mut authors = strings(&root, "authors", true)?;
    if authors.is_empty()
        && let Some(a) = str_of(&root, "author")?
    {
        authors = vec![a];
    }
    let dependencies = parse_dependencies(&root, &id)?;
    let exports = strings(&root, "exports", false)?;
    if let Some(x) = exports.iter().find(|x| !is_dll_name(x)) {
        return Err(bad(format!("exports: '{x}' must be a .dll file name in the mod folder")));
    }
    let load_before = ids(&root, "loadBefore")?;
    let load_after = ids(&root, "loadAfter")?;
    if load_before.contains(&id) || load_after.contains(&id) {
        return Err(bad("loadBefore/loadAfter must not name the mod itself"));
    }
    if let Some(x) = load_before.iter().find(|x| load_after.contains(x)) {
        return Err(bad(format!("'{x}' is in both loadBefore and loadAfter")));
    }
    // never a reason to refuse a mod: a stamp Kiln can't read is ignored
    let mut kiln_build = None;
    if let Some(kb) = root.get("kilnBuild").filter(|n| !n.is_null()) {
        if kb.is_object()
            && let Some(v) = kb.get("version").and_then(Node::as_str)
        {
            kiln_build = KilnBuild::from_parts(v, kb.get("created").and_then(Node::as_str));
        }
        if kiln_build.is_none() {
            warnings.push(r#"kilnBuild must be {"version": "<semver>+<build>", "created": "<UTC time>"} (ignored)"#.to_string());
        } else if let Some(a) = kb.get("api").filter(|n| !n.is_null()) {
            // the Gate: the mod API the mod compiled against (Kiln.Sdk since 0.2.0-dev.32 round 3); one that is not a version is left out
            match a.as_str().map(str::trim).filter(|t| SemVersion::try_parse(t).is_some()) {
                Some(t) => kiln_build.as_mut().unwrap().api = Some(t.to_string()),
                None => warnings.push(r#"kilnBuild.api must be the mod API version the mod compiled against, e.g. "0.2.29" (ignored)"#.to_string()),
            }
        }
    }
    // "built" (0.2.0-dev.32.17): when Kiln.Sdk built the mod, never a reason to refuse a mod (Manifest.cs, the same text)
    let built = match root.get("built").filter(|n| !n.is_null()) {
        None => None,
        Some(n) => {
            let t = n.as_str().map(str::trim).filter(|t| is_utc_time(t) && !t.starts_with("0000-")
                && crate::util::parse_rfc3339(t).is_some_and(|s| crate::util::rfc3339(s) == *t)).map(str::to_string);
            if t.is_none() {
                warnings.push(BUILT_WARNING.to_string());
            }
            t
        }
    };
    // the Gate (0.2.0-dev.32 round 3): "gate": 0 or 1, never a reason to refuse a mod (Manifest.cs, the same text)
    if root.get("gate").is_some_and(|g| !g.is_null()) && gate_member(&root).is_none() {
        warnings.push("gate must be 0 (built before the Gate) or 1 (built for it) (ignored)".to_string());
    }
    // "native" (since 0.2.0-dev.32) is the newer name of "advanced": hooks, symbols and raw memory, the Native tier
    // (docs/kiln/modding/tiers.md). Either opts in; both must agree (Manifest.cs, the same texts).
    let flag = |key: &str| -> Result<Option<bool>, Error> {
        match root.get(key) {
            None => Ok(None),
            Some(v) => v.as_bool().map(Some).ok_or_else(|| bad(format!("{key} must be true or false"))),
        }
    };
    let (advanced_key, native_key) = (flag("advanced")?, flag("native")?);
    if let (Some(a), Some(n)) = (advanced_key, native_key) {
        if a != n {
            return Err(bad("advanced and native are one setting (native is its newer name): give one of them, or both the same"));
        }
    }
    let advanced = native_key.or(advanced_key).unwrap_or(false);
    let steam_messages = match root.get("steamMessages") {
        None => false,
        Some(s) => s.as_bool().ok_or_else(|| bad("steamMessages must be true or false"))?,
    };
    let views_advanced = match str_of(&root, "views")?.as_deref() {
        None | Some("prepare") => false,
        Some("advanced") => true,
        Some(v) => return Err(bad(format!("views '{v}' must be prepare or advanced"))),
    };
    // never a reason to refuse a mod either: before update checks "updates" was a key nobody read
    let (updates, updates_error) = parse_updates(&root);
    if let Some(why) = updates_error {
        warnings.push(updates_warning(&why));
    }
    // nor is "icon": a mod without a readable one shows its engine's default emblem
    let (icon, icon_error) = parse_icon(&root);
    if let Some(why) = icon_error {
        warnings.push(icon_warning(&why));
    }
    // nor is "joinEffects": what the mod says it changes when players join is read by the launcher's asks only
    let (join_effects, join_warnings) = parse_join_effects(&root);
    warnings.extend(join_warnings);
    // nor is "changelog": a mod whose notes Kiln can't read just has no What's new
    let (changelog, changelog_warnings) = parse_changelog(&root, &parsed);
    warnings.extend(changelog_warnings);
    // the object initializer's order (Manifest.cs): name, entryType, description, license, url, incompatible,
    // features, tests
    let name = str_of(&root, "name")?.unwrap_or_else(|| id.clone());
    let entry_type = str_of(&root, "entryType")?;
    let description = str_of(&root, "description")?.unwrap_or_default();
    let license = str_of(&root, "license")?;
    let url = str_of(&root, "url")?;
    let incompatible = parse_incompatible(&root, &id)?;
    let features = strings(&root, "features", false)?;
    let tests = parse_tests(&root)?;
    let boot = root.get("boot").is_some_and(|b| b.as_bool() == Some(true) || b.as_str() == Some("required"));
    Ok(KilnManifest {
        id,
        name,
        version,
        parsed_version: parsed.to_string(),
        api_version: api,
        entry_assembly: entry.unwrap_or_default(),
        entry_type,
        side,
        clients,
        authors,
        description,
        license,
        url,
        dependencies,
        load_before,
        load_after,
        incompatible,
        features,
        exports,
        advanced,
        steam_messages,
        views_advanced,
        tests,
        kiln_build,
        built,
        boot,
        updates,
        icon,
        join_effects,
        changelog,
        warnings,
    })
}

// ---- the Gate (0.2.0-dev.32 round 3, DESIGN 3.3): a mod's generation ----
// Port of managed/Kiln.Host/GateGeneration.cs and native/services/content/registry/stage_generation.h; all three run
// native/services/content/tests/gate_generation_cases.json. 0 = built before the Gate (relative ops keep a game-value base:
// today's numbers), 1 = built for it (they stack on the value beneath). The first signal that answers decides: "gate": 0 | 1
// as written; "kilnBuild": {"api"} >= GATE_SWITCH_API; a mod of data only whose apiVersion's lower bound >= GATE_SWITCH_API;
// else 0. native.json: "gate" as written, else 0.

/// The mod API version of the release that ships the Gate (work-f4 sets it at release: this, GateGeneration.SwitchApi,
/// stage_generation.h kSwitchApi and gate_generation_cases.json in one change).
pub const GATE_SWITCH_API: &str = "0.2.33";

/// A version as the rules compare it: (major, minor, patch, release?) — a pre-release below its release; wildcards read 0.
type GateVer = (u64, u64, u64, bool);

/// The text is trimmed first (str::trim), as SemVersion::try_parse trims it (Codex R4-08: `>=\u{a0}0.2.33`).
fn gate_ver(text: &str) -> Option<GateVer> {
    let mut s = text.trim().split('+').next().unwrap_or("");
    let mut release = true;
    if let Some(dash) = s.find('-') {
        if dash + 1 >= s.len() {
            return None;
        }
        release = false;
        s = &s[..dash];
    }
    let mut parts = [0u64; 3];
    let mut rest = s;
    for i in 0..3 {
        let (p, more) = match rest.find('.') {
            Some(d) => (&rest[..d], Some(&rest[d + 1..])),
            None => (rest, None),
        };
        if matches!(p, "x" | "X" | "*") {
            return Some((parts[0], parts[1], parts[2], release));
        }
        if p.is_empty() || p.len() > 9 || !p.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        parts[i] = p.parse().ok()?;
        match more {
            None => return Some((parts[0], parts[1], parts[2], release)),
            Some(m) if i < 2 => rest = m,
            Some(_) => return None,
        }
    }
    Some((parts[0], parts[1], parts[2], release))
}

/// The lowest version a range admits, by its text: the smallest over the || alternatives of the largest lower bound in each
/// (bare versions, comparators, ^ ~ =, hyphen ranges, wildcards, Maven intervals; an exclusive lower bound counts as its
/// version). Each alternative and each version is trimmed as VersionRange::try_parse trims it (str::trim: Unicode whitespace
/// too). None: not a range these rules read.
fn gate_floor(text: &str) -> Option<GateVer> {
    const OPS: [&str; 7] = [">=", "<=", ">", "<", "=", "^", "~"];
    let mut floor: Option<GateVer> = None;
    for raw in text.split("||") {
        let alt = raw.trim();
        if alt.is_empty() {
            return None;
        }
        let mut lo: GateVer = (0, 0, 0, true);
        if alt.starts_with('[') || alt.starts_with('(') {
            let mut low: Option<GateVer> = None;
            let b = alt.as_bytes();
            let mut at = 0;
            while at < b.len() {
                if b[at] == b' ' || b[at] == b',' {
                    at += 1;
                    continue;
                }
                if b[at] != b'[' && b[at] != b'(' {
                    return None;
                }
                let close = at + alt[at..].find([']', ')'])?;
                let inner = &alt[at + 1..close];
                let a = inner.split(',').next().unwrap_or("").trim();
                let v = if a.is_empty() { (0, 0, 0, true) } else { gate_ver(a)? };
                if low.is_none_or(|l| v < l) {
                    low = Some(v);
                }
                at = close + 1;
            }
            lo = low?;
        } else if alt != "*" {
            let mut tokens: Vec<String> = alt.split([' ', ',', '\t']).filter(|t| !t.is_empty()).map(str::to_string).collect();
            let mut i = 0;
            while i + 1 < tokens.len() {
                if OPS.contains(&tokens[i].as_str()) {
                    let next = tokens.remove(i + 1);
                    tokens[i].push_str(&next);
                }
                i += 1;
            }
            let mut i = 0;
            while i < tokens.len() {
                let t = &tokens[i];
                if i + 2 < tokens.len() && tokens[i + 1] == "-" {
                    let h = gate_ver(t)?;
                    gate_ver(&tokens[i + 2])?;
                    if lo < h {
                        lo = h;
                    }
                    i += 3;
                    continue;
                }
                let op = OPS.iter().find(|o| t.starts_with(**o)).copied().unwrap_or("");
                let ver = &t[op.len()..];
                if !(ver == "*" && op.is_empty()) {
                    let p = gate_ver(ver)?;
                    if op != "<" && op != "<=" && lo < p {
                        lo = p;
                    }
                }
                i += 1;
            }
        }
        if floor.is_none_or(|f| lo < f) {
            floor = Some(lo);
        }
    }
    floor
}

fn at_least_switch(v: GateVer) -> bool {
    gate_ver(GATE_SWITCH_API).is_some_and(|s| v >= s)
}

/// "gate" as written: 0 or 1 (an integer); anything else is no answer.
fn gate_member(root: &Node) -> Option<u8> {
    match root.get("gate").and_then(Node::as_number).and_then(|n| n.parse::<i64>().ok()) {
        Some(0) => Some(0),
        Some(1) => Some(1),
        _ => None,
    }
}

/// A kiln.mod.json's generation (GateGeneration.Of): 0 or 1. Err: the manifest is not one Kiln loads.
pub fn gate_generation(text: &str) -> Result<u8> {
    let m = parse_kiln(text)?;
    let root = jsonc::parse_tree(text).map_err(|e| Error::new(ErrorCode::Parse, format!("{KILN_MANIFEST}: not valid JSON ({e})")))?;
    if let Some(g) = gate_member(&root) {
        return Ok(g);
    }
    if m.kiln_build.as_ref().and_then(|b| b.api.as_deref()).and_then(gate_ver).is_some_and(at_least_switch) {
        return Ok(1);
    }
    if m.entry_assembly.is_empty() && gate_floor(m.api_version.trim()).is_some_and(at_least_switch) {
        return Ok(1);
    }
    Ok(0)
}

/// A native.json's generation: "gate" as written, else 0. Err: not a native.json Kiln loads.
pub fn native_gate_generation(text: &str) -> Result<u8> {
    parse_native(text)?;
    let root = jsonc::parse_tree(text).map_err(|e| Error::new(ErrorCode::Parse, format!("{NATIVE_MANIFEST}: not valid JSON ({e})")))?;
    Ok(gate_member(&root).unwrap_or(0))
}

/// File.ReadAllText: a BOM picks the encoding (UTF-8, UTF-16 LE/BE, UTF-32 LE), else UTF-8 (invalid bytes become
/// U+FFFD).
pub(crate) fn read_text(path: &Path) -> Result<String> {
    let b = std::fs::read(path).map_err(|e| Error::from(e).with_detail(path.display().to_string()))?;
    Ok(decode_text(&b))
}

pub(crate) fn decode_text(b: &[u8]) -> String {
    let utf16 = |data: &[u8], le: bool| {
        let units: Vec<u16> = data
            .chunks(2)
            .map(|c| if c.len() == 2 { if le { u16::from_le_bytes([c[0], c[1]]) } else { u16::from_be_bytes([c[0], c[1]]) } } else { 0xFFFD })
            .collect();
        String::from_utf16_lossy(&units)
    };
    if let Some(r) = b.strip_prefix(b"\xEF\xBB\xBF") {
        String::from_utf8_lossy(r).into_owned()
    } else if let Some(r) = b.strip_prefix(b"\xFF\xFE\x00\x00") {
        r.chunks(4)
            .map(|c| if c.len() == 4 { char::from_u32(u32::from_le_bytes([c[0], c[1], c[2], c[3]])).unwrap_or('\u{FFFD}') } else { '\u{FFFD}' })
            .collect()
    } else if let Some(r) = b.strip_prefix(b"\xFF\xFE") {
        utf16(r, true)
    } else if let Some(r) = b.strip_prefix(b"\xFE\xFF") {
        utf16(r, false)
    } else {
        String::from_utf8_lossy(b).into_owned()
    }
}

/// `<dir>/kiln.mod.json`, parsed and validated.
pub fn read_kiln(dir: &Path) -> Result<KilnManifest> {
    parse_kiln(&read_text(&dir.join(KILN_MANIFEST))?)
}

/// native.json `phase`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum NativePhase {
    Dllmain,
    #[default]
    Early,
    Boot,
    World,
}

/// `["a", "b"]` or `{"a": "<range>"}`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(untagged)]
pub enum IncompatibleSpec {
    Ids(Vec<String>),
    Ranges(std::collections::BTreeMap<String, String>),
}

impl Default for IncompatibleSpec {
    fn default() -> Self {
        IncompatibleSpec::Ids(Vec::new())
    }
}

/// `"a"` or `["a", "b"]`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(untagged)]
pub enum OneOrMany {
    One(String),
    Many(Vec<String>),
}

fn default_native_side() -> Side {
    Side::Client
}

fn yes() -> bool {
    true
}

/// native.json (schema/native.schema.json), as written.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct NativeManifest {
    #[serde(default, rename = "$schema", skip_serializing_if = "Option::is_none")]
    pub schema: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub format: Option<u32>,
    pub id: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    pub version: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub description: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub authors: Option<OneOrMany>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub license: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub url: Option<String>,
    #[serde(default = "default_native_side")]
    pub side: Side,
    /// None: Clients::default_for(side).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub clients: Option<Clients>,
    pub dlls: Vec<String>,
    #[serde(default)]
    pub phase: NativePhase,
    #[serde(default)]
    pub init: Option<String>,
    #[serde(default)]
    pub after: Vec<String>,
    #[serde(default)]
    pub before: Vec<String>,
    #[serde(default)]
    pub requires: Vec<String>,
    #[serde(default)]
    pub incompatible: IncompatibleSpec,
    #[serde(default = "yes")]
    pub enabled: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kiln: Option<String>,
    #[serde(default)]
    pub builds: Vec<String>,
    /// Where the author publishes new versions (`"updates"`, as in kiln.mod.json); None when absent or not readable.
    /// It never decides whether the mod loads.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub updates: Option<UpdatesSpec>,
    /// (dev.30) `.asi` plugins for Ultimate ASI Loader in the folder, '/'-separated: the Library writes this for an
    /// `.asi` package (crate::game_files). Such a package is placed in the game folder, never loaded by kiln-core, so
    /// `dlls` may be empty when this is not.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub asi: Vec<String>,
}

fn nbad(message: impl std::fmt::Display) -> Error {
    Error::new(ErrorCode::Schema, format!("{NATIVE_MANIFEST}: {message}"))
}

/// common.schema.json relPath: relative, '/' separated, no '..' component, no Windows-invalid characters.
pub fn is_rel_path(s: &str) -> bool {
    !s.is_empty()
        && !s.starts_with('/')
        && !s.contains(['\\', ':', '*', '?', '"', '<', '>', '|'])
        && !s.split('/').any(|c| c == "..")
}

fn opt_string(root: &Node, key: &str) -> Result<()> {
    match root.get(key) {
        None => Ok(()),
        Some(n) if n.is_null() || n.as_str().is_some() => Ok(()),
        Some(_) => Err(nbad(format!("'{key}' must be a string"))),
    }
}

fn id_list(root: &Node, key: &str) -> Result<()> {
    let Some(v) = root.get(key).filter(|n| !n.is_null()) else { return Ok(()) };
    if !v.is_array() {
        return Err(nbad(format!("'{key}' must be an array of mod ids")));
    }
    let mut seen = std::collections::BTreeSet::new();
    for e in v.elements() {
        let Some(s) = e.node.as_str() else {
            return Err(nbad(format!("'{key}' must be an array of mod ids")));
        };
        if !id_rule(s) {
            return Err(nbad(format!("{key}: '{s}' is not a valid mod id")));
        }
        if !seen.insert(s) {
            return Err(nbad(format!("{key}: '{s}' is listed twice")));
        }
    }
    Ok(())
}

fn init_rule(s: &str) -> bool {
    let mut c = s.chars();
    c.next().is_some_and(|f| f.is_ascii_alphabetic() || f == '_')
        && c.all(|x| x.is_ascii_alphanumeric() || matches!(x, '_' | '@' | '?' | '$'))
}

/// Parses (JSONC) and validates a native.json (rules of the schema: id pattern, semver, dll names, no init with
/// phase dllmain).
pub fn parse_native(text: &str) -> Result<NativeManifest> {
    let root = jsonc::parse_tree(text)
        .map_err(|e| Error::new(ErrorCode::Parse, format!("{NATIVE_MANIFEST}: not valid JSON ({e})")))?;
    if !root.is_object() {
        return Err(nbad("the file must contain one JSON object"));
    }
    if let Some(f) = root.get("format").filter(|n| !n.is_null()) {
        match f.as_number().and_then(|n| n.parse::<u64>().ok()) {
            Some(1) => {}
            Some(n) if n > 1 => return Err(nbad(format!("format {n} is newer than this version understands (1)"))),
            _ => return Err(nbad("format must be 1")),
        }
    }
    let id = match root.get("id").and_then(Node::as_str) {
        Some(id) => id,
        None if root.get("id").is_some_and(|n| !n.is_null()) => return Err(nbad("'id' must be a string")),
        None => return Err(nbad("'id' is required")),
    };
    if !id_rule(id) {
        return Err(nbad(format!("id '{id}' must match {ID_PATTERN}")));
    }
    let version = match root.get("version").and_then(Node::as_str) {
        Some(v) => v,
        None if root.get("version").is_some_and(|n| !n.is_null()) => return Err(nbad("'version' must be a string")),
        None => return Err(nbad("'version' is required")),
    };
    if SemVersion::try_parse(version).is_none() {
        return Err(nbad(format!("version '{version}' is not a semantic version (e.g. 1.2.0)")));
    }
    for k in ["$schema", "name", "description", "license", "url"] {
        opt_string(&root, k)?;
    }
    if let Some(a) = root.get("authors").filter(|n| !n.is_null())
        && a.as_str().is_none()
        && !(a.is_array() && a.elements().iter().all(|e| e.node.as_str().is_some_and(|s| !s.is_empty())))
    {
        return Err(nbad("'authors' must be a string or an array of non-empty strings"));
    }
    if let Some(s) = root.get("side").filter(|n| !n.is_null())
        && !matches!(s.as_str(), Some("server" | "client" | "both"))
    {
        return Err(nbad(format!("side {} must be server, client or both", s.raw(text))));
    }
    if let Some(c) = root.get("clients").filter(|n| !n.is_null())
        && !matches!(c.as_str(), Some("none" | "kiln" | "mod"))
    {
        return Err(nbad(format!("clients {} must be none, kiln or mod", c.raw(text))));
    }
    // an .asi package (game_files): its plugins, which Ultimate ASI Loader loads from the game folder
    let mut asi = 0;
    if let Some(a) = root.get("asi").filter(|n| !n.is_null()) {
        let bad = || nbad("'asi' must be an array of relative paths of .asi files in the mod folder, each once");
        if !a.is_array() {
            return Err(bad());
        }
        let mut seen = std::collections::BTreeSet::new();
        for e in a.elements() {
            match e.node.as_str() {
                Some(p) if is_rel_path(p) && ends_with_ci(p, ".asi") && p.len() > 4 && seen.insert(p) => asi += 1,
                _ => return Err(bad()),
            }
        }
    }
    let Some(dlls) = root.get("dlls").filter(|n| !n.is_null()) else {
        return Err(nbad("'dlls' is required (the DLLs to load, e.g. [\"my-mod.dll\"])"));
    };
    if !dlls.is_array() || (dlls.elements().is_empty() && asi == 0) {
        return Err(nbad("'dlls' must be a non-empty array of DLL paths"));
    }
    let mut seen = std::collections::BTreeSet::new();
    for e in dlls.elements() {
        let Some(d) = e.node.as_str() else {
            return Err(nbad("'dlls' must be a non-empty array of DLL paths"));
        };
        if !is_rel_path(d) || !ends_with_ci(d, ".dll") || d.len() <= 4 {
            return Err(nbad(format!("dlls: '{d}' must be a relative path of a .dll in the mod folder ('/' separators, no '..')")));
        }
        if !seen.insert(d) {
            return Err(nbad(format!("dlls: '{d}' is listed twice")));
        }
    }
    let phase = match root.get("phase").filter(|n| !n.is_null()) {
        None => NativePhase::Early,
        Some(p) => match p.as_str() {
            Some("early") => NativePhase::Early,
            Some("boot") => NativePhase::Boot,
            Some("world") => NativePhase::World,
            Some("dllmain") => NativePhase::Dllmain,
            _ => return Err(nbad(format!("phase {} must be early, boot, world or dllmain", p.raw(text)))),
        },
    };
    if let Some(i) = root.get("init").filter(|n| !n.is_null()) {
        match i.as_str() {
            Some(s) if init_rule(s) => {}
            _ => return Err(nbad(format!("init {} must be the name of an export of dlls[0] (or null)", i.raw(text)))),
        }
        if phase == NativePhase::Dllmain {
            return Err(nbad("init must be null for phase dllmain (the proxy only loads the DLL)"));
        }
    }
    for k in ["after", "before", "requires"] {
        id_list(&root, k)?;
    }
    if let Some(x) = root.get("incompatible").filter(|n| !n.is_null()) {
        if x.is_array() {
            id_list(&root, "incompatible")?;
        } else if x.is_object() {
            for m in x.members() {
                if !id_rule(&m.key) {
                    return Err(nbad(format!("incompatible: '{}' is not a valid mod id", m.key)));
                }
                let Some(r) = m.value.as_str() else {
                    return Err(nbad(format!("incompatible.{} must be a range", m.key)));
                };
                VersionRange::try_parse(r).map_err(|e| nbad(format!("incompatible '{}': {e}", m.key)))?;
            }
        } else {
            return Err(nbad("incompatible must be an array of ids or an object (id -> range)"));
        }
    }
    if let Some(e) = root.get("enabled")
        && e.as_bool().is_none()
    {
        return Err(nbad("enabled must be true or false"));
    }
    if let Some(k) = root.get("kiln").filter(|n| !n.is_null()) {
        let Some(r) = k.as_str() else { return Err(nbad("'kiln' must be a version range string")) };
        VersionRange::try_parse(r).map_err(|e| nbad(format!("kiln: {e}")))?;
    }
    if let Some(b) = root.get("builds").filter(|n| !n.is_null()) {
        let ok = b.is_array()
            && b.elements().iter().all(|e| {
                e.node.as_str().is_some_and(|s| s.len() == 64 && s.bytes().all(|c| c.is_ascii_hexdigit()))
            });
        if !ok {
            return Err(nbad("builds must be an array of sha256 hex strings"));
        }
    }
    // "updates" is read by its own rules and never refuses the file: a value that breaks one is left out
    let (updates, _) = parse_updates(&root);
    let mut value = root.to_value();
    if let Some(o) = value.as_object_mut() {
        o.remove("updates");
    }
    let mut native = serde_json::from_value::<NativeManifest>(value).map_err(nbad)?;
    native.updates = updates;
    Ok(native)
}

/// `<dir>/native.json`, parsed and validated.
pub fn read_native(dir: &Path) -> Result<NativeManifest> {
    parse_native(&read_text(&dir.join(NATIVE_MANIFEST))?)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The Gate: the cases Kiln.Host.Tests (GateGenerationTests) and kiln.content's registry_stage_generation_test run.
    #[test]
    fn gate_generation_agrees_with_the_shared_cases() {
        let cases: serde_json::Value =
            serde_json::from_str(include_str!("../../../native/services/content/tests/gate_generation_cases.json")).unwrap();
        assert_eq!(cases["switchApi"], GATE_SWITCH_API);
        let mut n = 0;
        let mut wrong = Vec::new();
        for c in cases["cases"].as_array().unwrap() {
            let want = c["generation"].as_u64().unwrap() as u8;
            // a string is the file's text, read as it is (Codex R4-08: a trailing comma or a comment survives); an object is serialized
            let text = |v: &serde_json::Value| v.as_str().map_or_else(|| v.to_string(), str::to_string);
            let got = if let Some(m) = c.get("manifest") {
                gate_generation(&text(m))
            } else {
                native_gate_generation(&text(&c["native"]))
            };
            if got.as_ref().ok() != Some(&want) {
                wrong.push(format!("case {}: {got:?}", c["name"]));
            }
            n += 1;
        }
        assert!(wrong.is_empty(), "{}", wrong.join("\n"));
        assert!(n >= 25, "{n} cases");
    }

    #[test]
    fn gate_and_kiln_build_api_are_read_with_the_hosts_warnings() {
        let m = parse_kiln(r#"{"id": "m", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "gate": 1, "kilnBuild": {"version": "0.2.0-dev+20261128.0f0f0f0", "api": "0.2.29"}}"#).unwrap();
        assert!(m.warnings.is_empty(), "{:?}", m.warnings);
        assert_eq!(m.kiln_build.as_ref().and_then(|b| b.api.as_deref()), Some("0.2.29"));
        let bad = parse_kiln(r#"{"id": "m", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "gate": "yes", "kilnBuild": {"version": "0.2.0-dev", "api": "soon"}}"#).unwrap();
        assert!(bad.warnings.iter().any(|w| w.starts_with("gate must be 0")), "{:?}", bad.warnings);
        assert!(bad.warnings.iter().any(|w| w.starts_with("kilnBuild.api must be")), "{:?}", bad.warnings);
        assert_eq!(gate_generation(r#"{"id": "m", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "gate": "yes"}"#).unwrap(), 0);
        assert_eq!(gate_floor("0.2.20 - 0.2.24 || >=0.2.29"), gate_ver("0.2.20"));
        assert_eq!(gate_floor("<0.3"), Some((0, 0, 0, true)));
    }

    /// `"built"` (0.2.0-dev.32.17): the UTC time Kiln.Sdk built the mod; a value that is not one is ignored with a
    /// warning (Manifest.cs has the same text), never a reason to refuse the mod.
    #[test]
    fn built_is_read_and_a_bad_one_only_warns() {
        let m = parse_kiln(r#"{"id": "m", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "built": "2026-12-01T08:25:00Z"}"#).unwrap();
        assert!(m.warnings.is_empty(), "{:?}", m.warnings);
        assert_eq!(m.built.as_deref(), Some("2026-12-01T08:25:00Z"));
        let none = parse_kiln(r#"{"id": "m", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll"}"#).unwrap();
        assert_eq!(none.built, None);
        for bad in [r#""yesterday""#, r#""2026-12-01 08:25:00""#, "17", "{}"] {
            let m = parse_kiln(&format!(r#"{{"id": "m", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "built": {bad}}}"#)).unwrap();
            assert_eq!(m.built, None, "{bad}");
            assert_eq!(m.warnings, vec![BUILT_WARNING.to_string()], "{bad}");
        }
    }

    fn b(v: &str, c: Option<&str>) -> KilnBuild {
        KilnBuild::from_parts(v, c).unwrap()
    }

    /// The same cases as Kiln.Host.Tests' NewerRuntimeTests.Builds_order_by_version_then_commit_time_then_day.
    #[test]
    fn builds_order_by_version_then_commit_time_then_day() {
        let old = b("0.2.0-dev+20261106.10a0d37", Some("2026-11-06T10:54:02Z"));
        let new = b("0.2.0-dev+20261106.0f0a3f6", Some("2026-11-06T12:12:16Z"));
        assert!(new.is_newer_than(&old));
        assert!(!old.is_newer_than(&new));
        assert!(!new.is_newer_than(&new));
        assert!(!b("0.2.0-dev+20261106.0f0a3f6", None).is_newer_than(&old));
        assert!(b("0.2.0-dev+20261107.0f0a3f6", None).is_newer_than(&old));
        assert!(b("0.2.1-dev+20261101.0f0a3f6", Some("2026-11-01T00:00:00Z")).is_newer_than(&old));
        assert!(!b("0.2.0-dev+20261201.0f0a3f6", Some("2026-12-01T00:00:00Z")).is_newer_than(&b("0.3.0", None)));
        assert!(KilnBuild::from_parts("not a version", None).is_none());
        assert_eq!(b("0.2.0", Some("yesterday")).created, None);
    }

    /// The same cases as Kiln.Host.Tests' NewerRuntimeTests.A_numbered_release_is_one_build_whatever_its_commit_times. 32.23's
    /// runtime was built at 8fdcec3 (06:59Z) and its SDK at 2fc1f50 (07:55Z): every mod built with that SDK was named as
    /// needing a newer Kiln on the 32.23 runtime.
    #[test]
    fn a_numbered_release_is_one_build_whatever_its_commit_times() {
        let runtime = b("0.2.0-dev.32.23+20261206.8fdcec3", Some("2026-12-06T06:59:00Z"));
        let sdk = b("0.2.0-dev.32.23+20261206.2fc1f50", Some("2026-12-06T07:55:00Z"));
        assert!(!sdk.is_newer_than(&runtime));
        assert!(!runtime.is_newer_than(&sdk));
        assert!(!b("0.2.0-dev.32.23+20261207.2fc1f50", None).is_newer_than(&b("0.2.0-dev.32.23+20261206.8fdcec3", None)));
        assert!(!b("0.3.0+20270102.2fc1f50", Some("2027-01-02T00:00:00Z")).is_newer_than(&b("0.3.0+20270101.8fdcec3", Some("2027-01-01T00:00:00Z"))));
        // the release number still orders: a later release, a quick fix
        assert!(b("0.2.0-dev.32.24+20261206.1111111", Some("2026-12-06T01:00:00Z")).is_newer_than(&runtime));
        assert!(b("0.2.0-dev.32.23.1+20261206.1111111", Some("2026-12-06T01:00:00Z")).is_newer_than(&runtime));
        // a dev build of a working version (VERSION's 0.2.0-dev, 0.0.0-unknown) still orders by its time, then its day
        assert!(b("0.0.0-unknown+20261107.0f0a3f6", None).is_newer_than(&b("0.0.0-unknown+20261106.0f0a3f6", None)));
    }

    /// Keep these cases in sync with NewerRuntimeTests.Build_stamp_version_shapes_and_metadata.
    #[test]
    fn build_stamp_version_shapes_and_metadata() {
        for (version, numbered) in [
            ("0.2.0", true),
            ("0.2.0-dev.32", true),
            ("0.2.0-dev.32.23", true),
            ("0.2.0-dev.32.23.1", true),
            ("0.2.0-1", true),
            ("0.2.0-0", true),
            ("0.2.0-beta.1", true),
            ("0.2.0-dev.local.20261206.123456", true),
            ("0.2.0-dev.999999999999999999999999999999", true),
            (" V0.2-dev.32.23 \t", true),
            ("0.2.0-dev", false),
            ("0.0.0-unknown", false),
            ("0.2.0-dev.local", false),
            ("0.2.0-beta1", false),
            ("0.2.0-dev.32.23-test", false),
        ] {
            // Metadata is not the release identity (including beta update IDs). The stamp parser only validates the core.
            for suffix in ["", "+20261206.old", "+beta.1", "+arbitrary.metadata", "+", "+20261206.old+extra"] {
                for created in [Some(" 2026-12-06T10:00:00Z\n"), None, Some("yesterday")] {
                    let old = b(&format!("{version}{suffix}"), created);
                    let newer = b(&format!("{version}+20261207.new"), Some("2026-12-07T10:00:00Z"));
                    let can_order = old.created.is_some() || suffix.starts_with("+20261206.");
                    assert_eq!(newer.is_newer_than(&old), !numbered && can_order, "{version}{suffix}: {created:?}");
                    assert!(!old.is_newer_than(&newer), "{version}{suffix}: {created:?}");
                }
            }
            assert_eq!(b(version, Some(" 2026-12-06T10:00:00Z\n")).created.as_deref(), Some("2026-12-06T10:00:00Z"));
        }
        for version in ["0.2.0-dev.01", "0.2.0-01", "0.2.0-dev.32.00", "0.2.0-dev.32.", "0.2.0-dev.١"] {
            assert!(KilnBuild::from_parts(version, None).is_none(), "{version}");
        }
    }

    #[test]
    fn invalid_created_times_use_the_day_in_both_implementations() {
        let old = b("0.2.0-dev+20261106.10a0d37", Some("2026-11-06T10:54:02Z"));
        for created in [
            None,
            Some(""),
            Some("yesterday"),
            Some("2026-12-06T10:00:00+00:00"),
            Some("2026-12-06T10:00:00.000Z"),
            Some("٢026-12-06T10:00:00Z"),
            Some("2026-12-06T10:00:0٠Z"),
        ] {
            let same_day = b("0.2.0-dev+20261106.new", created);
            assert!(!same_day.is_newer_than(&old), "{created:?}");
            assert_eq!(same_day.created, None, "{created:?}");
            assert!(b("0.2.0-dev+20261107.new", created).is_newer_than(&old), "{created:?}");
        }
    }

    fn example(name: &str) -> String {
        std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../schema/examples").join(name)).unwrap()
    }

    #[test]
    fn native_examples_parse() {
        let n = parse_native(&example("native.json")).unwrap();
        assert_eq!((n.id.as_str(), n.phase, n.dlls.len()), ("creative-mode", NativePhase::Early, 2));
        assert_eq!(n.init.as_deref(), Some("kiln_native_init"));
        let p = parse_native(&example("native-plain.json")).unwrap();
        assert_eq!((p.phase, p.side, p.enabled, p.init), (NativePhase::Dllmain, Side::Client, true, None));
    }

    #[test]
    fn native_rules() {
        let base = r#"{"id": "m", "version": "1.0.0", "dlls": ["m.dll"]"#;
        let with = |extra: &str| format!("{base}{extra}}}");
        assert!(parse_native(&with("")).is_ok());
        // Enshrouded ModLoader 0.6.15 writes its native.json with the exe's hash in upper case; kiln-core compares
        // case-insensitively, so the Library reads it too
        assert!(parse_native(&with(r#", "builds": ["5D9EF2F140B8ED49E30DBEE655841B89D08BAEC20F799A1817E171A18A850C77"]"#)).is_ok());
        for (extra, want) in [
            (r#", "phase": "dllmain", "init": "go""#, "init must be null for phase dllmain"),
            (r#", "format": 2"#, "format 2 is newer"),
            (r#", "phase": "late""#, "phase \"late\" must be"),
            (r#", "after": ["Bad"]"#, "after: 'Bad' is not a valid mod id"),
            (r#", "builds": ["ABC"]"#, "builds must be"),
            (r#", "builds": ["5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c7g"]"#, "builds must be"),
            (r#", "kiln": "abc""#, "kiln: version range"),
            (r#", "init": "1x""#, "init \"1x\" must be"),
        ] {
            let e = parse_native(&with(extra)).unwrap_err();
            assert_eq!(e.code, ErrorCode::Schema, "{extra}");
            assert!(e.message.contains(want), "{extra}: {}", e.message);
        }
        for dlls in [r#"[]"#, r#"["../m.dll"]"#, r#"["m.exe"]"#, r#"["a\\m.dll"]"#, r#"["/m.dll"]"#, r#"["m.dll", "m.dll"]"#] {
            let t = format!(r#"{{"id": "m", "version": "1", "dlls": {dlls}}}"#);
            assert!(parse_native(&t).is_err(), "{dlls}");
        }
        assert!(parse_native(r#"{"id": "m", "version": "1", "dlls": ["lib/m.DLL"],}"#).is_ok());
        assert_eq!(parse_native("{").unwrap_err().code, ErrorCode::Parse);
        assert_eq!(parse_native(r#"{"version": "1", "dlls": ["m.dll"]}"#).unwrap_err().message, "native.json: 'id' is required");
    }

    const BASE: &str = r#"{"id": "m", "version": "1.2.0", "apiVersion": "0.2", "entryAssembly": "M.dll""#;

    fn with_updates(updates: &str) -> KilnManifest {
        parse_kiln(&format!(r#"{BASE}, "updates": {updates}}}"#)).unwrap_or_else(|e| panic!("{updates} refused the manifest: {e}"))
    }

    #[test]
    fn updates_is_read_into_its_union() {
        let m = with_updates(r#"{"provider": "github", "repository": "example/mod", "tagPattern": "mods/example/v{version}", "asset": "mod-{version}.zip", "channel": "prerelease"}"#);
        assert_eq!(m.updates, Some(UpdatesSpec::Github {
            repository: "example/mod".into(), tag_pattern: "mods/example/v{version}".into(), asset: Some("mod-{version}.zip".into()), channel: UpdateChannel::Prerelease }));
        assert!(m.warnings.is_empty());
        let m = with_updates(r#"{"provider": "github", "repository": "example/mod"}"#);
        assert_eq!(m.updates, Some(UpdatesSpec::Github { repository: "example/mod".into(), tag_pattern: "v{version}".into(), asset: None, channel: UpdateChannel::Stable }));
        let m = with_updates(r#"{"provider": "nexus", "gameId": 5811, "modId": 310, "fileChainId": "90310"}"#);
        assert_eq!(m.updates, Some(UpdatesSpec::Nexus { game_id: 5811, mod_id: 310, file_chain_id: "90310".into() }));
        // the union has the same shape in JSON as in the manifest
        let json = serde_json::to_value(m.updates.as_ref().unwrap()).unwrap();
        assert_eq!(json, serde_json::json!({"provider": "nexus", "gameId": 5811, "modId": 310, "fileChainId": "90310"}));
        assert_eq!(serde_json::from_value::<UpdatesSpec>(json).unwrap(), m.updates.unwrap());
        let github: UpdatesSpec = serde_json::from_value(serde_json::json!({"provider": "github", "repository": "a/b"})).unwrap();
        assert_eq!(github, UpdatesSpec::Github { repository: "a/b".into(), tag_pattern: "v{version}".into(), asset: None, channel: UpdateChannel::Stable });
    }

    /// The rule a reviewer looks at first: nothing in "updates" can cost a mod its loading, and every value that is
    /// not read says so.
    #[test]
    fn a_bad_updates_never_refuses_the_manifest_and_always_warns() {
        let plain = parse_kiln(&format!("{BASE}}}")).unwrap();
        for updates in [
            r#""https://example.org/feed.json""#, "[]", "7", "true", "{}",
            r#"{"provider": 7}"#,
            r#"{"provider": "gitlab", "project": "a/b"}"#,
            r#"{"provider": "github"}"#,
            r#"{"provider": "github", "repository": "https://github.com/a/b"}"#,
            r#"{"provider": "github", "repository": "a/.."}"#,
            r#"{"provider": "github", "repository": "a/b", "tagPattern": "{version}-{version}"}"#,
            r#"{"provider": "github", "repository": "a/b", "tagPattern": "a/../v{version}"}"#,
            r#"{"provider": "github", "repository": "a/b", "tagPattern": "release"}"#,
            r#"{"provider": "github", "repository": "a/b", "tagPattern": "v{version}*"}"#,
            r#"{"provider": "github", "repository": "a/b", "tagPattern": 1}"#,
            r#"{"provider": "github", "repository": "a/b", "asset": "dist/mod-{version}.zip"}"#,
            r#"{"provider": "github", "repository": "a/b", "asset": "mod-{version}-{version}.zip"}"#,
            r#"{"provider": "github", "repository": "a/b", "asset": "mod-{tag}.zip"}"#,
            r#"{"provider": "github", "repository": "a/b", "asset": "..zip"}"#,
            r#"{"provider": "github", "repository": "a/b", "asset": ""}"#,
            r#"{"provider": "github", "repository": "a/b", "channel": "nightly"}"#,
            r#"{"provider": "github", "repository": "a/b", "url": "https://example.org"}"#,
            r#"{"provider": "github", "repository": "a/b", "gameId": 5811}"#,
            r#"{"provider": "nexus", "gameId": 1704, "modId": 310, "fileChainId": "90310"}"#,
            r#"{"provider": "nexus", "gameId": 5811.0, "modId": 310, "fileChainId": "90310"}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": "310", "fileChainId": "90310"}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": 0, "fileChainId": "90310"}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": -3, "fileChainId": "90310"}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": 1e3, "fileChainId": "90310"}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": 310}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": 310, "fileChainId": "a/b"}"#,
            r#"{"provider": "nexus", "gameId": 5811, "modId": 310, "fileChainId": "90310", "repository": "a/b"}"#,
        ] {
            let m = with_updates(updates);
            assert_eq!(m.updates, None, "{updates}");
            let w: Vec<&String> = m.warnings.iter().filter(|w| w.starts_with("\"updates\" is not read")).collect();
            assert_eq!((w.len(), m.warnings.len()), (1, 1), "{updates}: {:?}", m.warnings);
            // everything else of the manifest is what it is without the key
            assert_eq!(KilnManifest { warnings: Vec::new(), ..m }, plain, "{updates}");
        }
        // null is "none", as for every optional key
        let m = with_updates("null");
        assert_eq!((m.updates.clone(), m.warnings.len()), (None, 0));
        assert_eq!(m, plain);
    }

    /// A manifest without the key is what it was before the key existed: no field of it in the parsed value's JSON.
    #[test]
    fn a_manifest_without_updates_has_no_trace_of_the_key() {
        let m = parse_kiln(&format!("{BASE}}}")).unwrap();
        let v = serde_json::to_value(&m).unwrap();
        assert!(v.get("updates").is_none(), "{v}");
        assert!(m.warnings.is_empty());
        let n = parse_native(r#"{"id": "m", "version": "1.0.0", "dlls": ["m.dll"]}"#).unwrap();
        assert!(serde_json::to_value(&n).unwrap().get("updates").is_none());
    }

    #[test]
    fn native_json_reads_updates_and_is_never_refused_for_it() {
        let base = r#"{"id": "m", "version": "1.0.0", "dlls": ["m.dll"]"#;
        let n = parse_native(&format!(r#"{base}, "updates": {{"provider": "github", "repository": "a/b", "asset": "m-{{version}}.zip"}}}}"#)).unwrap();
        assert_eq!(n.updates, Some(UpdatesSpec::Github { repository: "a/b".into(), tag_pattern: "v{version}".into(), asset: Some("m-{version}.zip".into()), channel: UpdateChannel::Stable }));
        let plain = parse_native(&format!("{base}}}")).unwrap();
        for bad in [r#""x""#, "7", r#"{"provider": "github"}"#, r#"{"provider": "nexus", "gameId": 1}"#, r#"{"provider": "github", "repository": "a/b", "x": 1}"#] {
            assert_eq!(parse_native(&format!(r#"{base}, "updates": {bad}}}"#)).unwrap(), plain, "{bad}");
        }
    }

    #[test]
    fn asset_templates() {
        for ok in ["mod.zip", "mod-{version}.zip", "{version}", "a_b-{version}.7z", &"a".repeat(200)] {
            assert!(is_asset_template(ok), "{ok}");
        }
        for bad in ["", ".", "..", "a..b", "a/b.zip", "a\\b.zip", "{version}{version}", "mod-{Version}.zip", "mod {version}.zip", "mod-{version", "m\u{e9}.zip", &"a".repeat(201)] {
            assert!(!is_asset_template(bad), "{bad}");
        }
        // the name uses the version as the tag spells it, and is checked again once it is filled in
        assert_eq!(expand_asset("mod-{version}.zip", "1.2").as_deref(), Some("mod-1.2.zip"));
        assert_eq!(expand_asset("mod.zip", "1.2.3").as_deref(), Some("mod.zip"));
        assert_eq!(expand_asset("mod-{version}.zip", "1.0.0+build.5"), None, "a + is not a file-name character here");
        assert_eq!(expand_asset("mod-{version}.zip", "1/2"), None);
        assert_eq!(expand_asset(&format!("{}{{version}}", "a".repeat(191)), "1.0.0-beta.10"), None, "over 200 once filled in");
        assert_eq!(expand_asset("a/{version}", "1"), None);
    }

    /// kiln.mod.json and native.json describe "updates" with one text, and the schema's key lists are the reader's.
    #[test]
    fn both_schemas_describe_updates_alike_and_list_the_readers_keys() {
        let schema = |name: &str| -> serde_json::Value {
            serde_json::from_str(&std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../schema").join(name)).unwrap()).unwrap()
        };
        let kiln = schema("kiln.mod.schema.json")["properties"]["updates"].clone();
        assert!(kiln.is_object());
        assert_eq!(kiln, schema("native.schema.json")["properties"]["updates"]);
        let keys = |i: usize| -> Vec<String> {
            let then = &kiln["allOf"][i]["then"];
            assert_eq!(then["additionalProperties"], false);
            let mut k: Vec<String> = then["properties"].as_object().unwrap().keys().cloned().collect();
            k.sort();
            k
        };
        assert_eq!(keys(0), ["asset", "channel", "provider", "repository", "tagPattern"]);
        assert_eq!(keys(1), ["fileChainId", "gameId", "modId", "provider"]);
        // a finding of the schema about "updates" is never an error: the mod loads
        assert_eq!(kiln["x-kiln-severity"], "warning");
    }

    #[test]
    fn a_mod_without_entry_assembly_is_a_mod_of_data_only() {
        let m = parse_kiln(r#"{"id": "pack-only", "version": "1.0.0", "apiVersion": "0.2", "side": "both"}"#).unwrap();
        assert_eq!((m.entry_assembly.as_str(), m.clients), ("", Clients::Mod));
        let m = parse_kiln(r#"{"id": "n", "version": "1", "apiVersion": "0.2", "entryAssembly": null}"#).unwrap();
        assert_eq!(m.entry_assembly, "");
        assert!(parse_kiln(r#"{"id": "n", "version": "1", "apiVersion": "0.2", "entryAssembly": ""}"#).is_err());
        assert!(parse_kiln(r#"{"id": "n", "version": "1", "apiVersion": "0.2", "entryAssembly": "n.dll"}"#).is_ok());
    }

    /// Half a surrogate pair in a `"joinEffects"` description or its language tag (kiln lint refuses such a file as JSON,
    /// KL001, so this is not a shared fixture; ManifestTests.Join_effects_with_half_a_surrogate_pair is the C# side): the
    /// description is not read, with its warning, and the declaration stays.
    #[test]
    fn join_effects_with_half_a_surrogate_pair_drop_the_description() {
        for je in [r#"{"changes":["characters"],"description":"Wards \uD800 everyone."}"#, r#"{"changes":["characters"],"description":{"en":"Wards.","\uD800":"x"}}"#] {
            let m = parse_kiln(&format!(r#"{{"id":"m","version":"1.2.0","apiVersion":"0.2","entryAssembly":"M.dll","joinEffects":{je}}}"#)).unwrap();
            let join = m.join_effects.expect(je);
            assert_eq!(join.changes, ["characters"], "{je}");
            assert!(join.description.is_empty(), "{je}");
            assert_eq!(m.warnings, [JOIN_DESCRIPTION_WARNING], "{je}");
        }
    }

    /// Half a surrogate pair in a `"changelog"` note or version (kiln lint refuses such a file as JSON, KL001, so this is not a
    /// shared fixture; ManifestTests.Changelog_with_half_a_surrogate_pair is the C# side): that entry is not read, with its warning,
    /// and the other entries are.
    #[test]
    fn changelog_with_half_a_surrogate_pair_drops_that_entry() {
        for (bad, why) in [
            (r#"{"version":"1.1.0","notes":["Wards \uD800 everyone."]}"#, CHANGELOG_NOTES_RULE),
            (r#"{"version":"1.1.0\uD800","notes":["Fine."]}"#, "'version' must be a semantic version such as 1.2.0"),
            (r#"{"version":"1.1.0","date":"2026-12-0\uD800","notes":["Fine."]}"#, "'date' must be a day such as 2026-12-07"),
        ] {
            let m = parse_kiln(&format!(r#"{{"id":"m","version":"1.2.0","apiVersion":"0.2","entryAssembly":"M.dll","changelog":[{bad},{{"version":"1.2.0","notes":["Kept."]}}]}}"#)).unwrap();
            assert_eq!(m.changelog, [ChangelogEntry { version: "1.2.0".into(), date: None, notes: vec!["Kept.".into()] }], "{bad}");
            assert_eq!(m.warnings, [changelog_entry_warning(1, why)], "{bad}");
        }
    }

    /// The limits apply from the newest entry down (ManifestTests.Changelog_cuts_to_the_total_of_characters_from_the_newest_down is
    /// the C# side): the first entry that would pass 64 entries or 32768 characters of notes is dropped with every older one, with
    /// one warning. 30 notes of 500 characters are 15000 characters, so two such entries fit and a third does not.
    #[test]
    fn changelog_cuts_to_the_total_of_characters_from_the_newest_down() {
        let note = format!("\"{}\"", "x".repeat(500));
        let entry = |version: &str, notes: usize| format!(r#"{{"version":"{version}","notes":[{}]}}"#, vec![note.as_str(); notes].join(","));
        let parse = |entries: &[String]| parse_kiln(&format!(r#"{{"id":"m","version":"1.2.0","apiVersion":"0.2","entryAssembly":"M.dll","changelog":[{}]}}"#, entries.join(","))).unwrap();
        // written oldest first; 1.0.0 would take the total to 33000 and breaks the limit, 0.9.0 alone would fit but is older
        let m = parse(&[entry("0.9.0", 1), entry("1.0.0", 6), entry("1.1.0", 30), entry("1.2.0", 30)]);
        assert_eq!(m.changelog.iter().map(|e| e.version.as_str()).collect::<Vec<_>>(), ["1.2.0", "1.1.0"]);
        assert_eq!(m.warnings, [CHANGELOG_LIMIT_WARNING]);
        // two full entries are 30000 characters, within the limit: nothing is cut and nothing is said
        let edge = parse(&[entry("1.2.0", 30), entry("1.1.0", 30)]);
        assert_eq!(edge.changelog.iter().map(|e| e.version.as_str()).collect::<Vec<_>>(), ["1.2.0", "1.1.0"]);
        assert!(edge.warnings.is_empty());
        // an astral character counts 2 (UTF-16), so 250 of them are one full note and 251 are too long
        let fire = |n: usize| "\u{1F525}".repeat(n);
        let one = |n: usize| parse(&[format!(r#"{{"version":"1.2.0","notes":["{}"]}}"#, fire(n))]);
        assert_eq!(one(250).changelog.len(), 1);
        assert!(one(251).changelog.is_empty());
    }

    /// A `"changelog"` is never a reason to refuse a mod, whatever it holds (ManifestTests.Changelog_never_refuses_a_mod).
    #[test]
    fn changelog_never_refuses_a_mod() {
        for changelog in [r#""x""#, "7", "{}", r#"[1,[],null,"v",{}]"#, r#"[{"version":"9.9.9","notes":["a"]}]"#] {
            let m = parse_kiln(&format!(r#"{{"id":"m","version":"1.2.0","apiVersion":"0.2","entryAssembly":"M.dll","changelog":{changelog}}}"#)).unwrap();
            assert!(m.changelog.is_empty(), "{changelog}");
            assert!(!m.warnings.is_empty() && m.warnings.iter().all(|w| w.starts_with("\"changelog\"")), "{changelog}: {:?}", m.warnings);
        }
    }

    #[test]
    fn kiln_id_rule_and_files() {
        assert!(is_mod_id("a.b-c_d") && is_mod_id("abc\n") && !is_mod_id("Abc") && !is_mod_id(&"a".repeat(65)));
        let dir = std::env::temp_dir().join(format!("kiln-manifest-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let text = r#"{"id": "x", "version": "1.2", "apiVersion": "0.2", "entryAssembly": "X.dll", "side": "client"}"#;
        let mut bom = b"\xEF\xBB\xBF".to_vec();
        bom.extend_from_slice(text.as_bytes());
        std::fs::write(dir.join(KILN_MANIFEST), &bom).unwrap();
        let m = read_kiln(&dir).unwrap();
        assert_eq!((m.parsed_version.as_str(), m.clients), ("1.2.0", Clients::Mod));
        let utf16: Vec<u8> = [0xFF, 0xFE].into_iter().chain(text.encode_utf16().flat_map(|u| u.to_le_bytes())).collect();
        std::fs::write(dir.join(KILN_MANIFEST), utf16).unwrap();
        assert_eq!(read_kiln(&dir).unwrap().id, "x");
        assert_eq!(read_kiln(&dir.join("missing")).unwrap_err().code, ErrorCode::NotFound);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
