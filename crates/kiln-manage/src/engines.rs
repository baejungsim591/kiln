//! Every Enshrouded mod engine Kiln knows: its proxy DLL names, the markers that identify its files, and what the
//! launcher tells a player about it (docs/kiln/universal-loader.md).
//!
//! - [`classify_markers`]: which engine a DLL belongs to, from its exports and the texts inside it (ASCII or UTF-16LE,
//!   case ignored). `pe::classify_bytes` calls it after its own Kiln / EMF / ShroudForge checks.
//! - [`scan_proxies`]: every DLL under a proxy name next to the game, classified.
//! - [`detect_dll`] / [`detect_folder`] / [`detect_file`]: the Library's detection of mods made for other engines
//!   (`library::detect` calls them), each with a reason a player can read.
//! - [`register_loader`]: how support for an engine's mod kind plugs in. A kind with a registered loader is imported
//!   through it; a kind without one is skipped with its "support is coming" reason, never imported as a plain DLL.
//!
//! The tool words and markers start from EMF's `src/core/known_tools.txt` and the archive rules of its
//! `src/nexus/classify.h` (github.com/matenm/emf-enshrouded, MIT); the other markers come from each engine's public
//! source and docs. EML's formats were learned from its documentation only.

use crate::library::{DetectKind, Detected, ImportReport, ImportSource};
use crate::paths::DataDirs;
use crate::pe::{ProxyClass, ProxyKind};
use crate::Result;
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::{OnceLock, RwLock};

/// File names DLL mods and loaders use to get into the game (the game imports them, or a DLL it imports loads them).
/// Kiln itself owns only `dinput8.dll`.
pub const PROXY_NAMES: [&str; 13] = [
    "dinput8.dll",
    "dbghelp.dll",
    "dbgcore.dll",
    "umpdc.dll",
    "cfgmgr32.dll",
    "winmm.dll",
    "powrprof.dll",
    "iphlpapi.dll",
    "version.dll",
    "xinput1_4.dll",
    "xinput9_1_0.dll",
    "dxgi.dll",
    "steam_api64.dll",
];

/// The names OptiScaler's DLL is installed under in the game folder (its docs and installer). Not part of
/// [`PROXY_NAMES`]: d3d12.dll, wininet.dll and winhttp.dll are no mod loaders' names, and the names both lists share
/// keep their rules. A file under one of them is OptiScaler only when its contents say so ([`classify_markers`]).
pub const OPTISCALER_NAMES: [&str; 7] =
    ["dxgi.dll", "winmm.dll", "version.dll", "dbghelp.dll", "d3d12.dll", "wininet.dll", "winhttp.dll"];

/// The largest OptiScaler.ini read (the shipped one is tens of KiB); kiln.ui reads none larger either.
pub const OPTISCALER_INI_MAX: u64 = 4 * 1024 * 1024;

/// What OptiScaler.ini sets that decides for Kiln's in-game overlay (kiln.ui reads it the same way:
/// native/services/ui/overlay_optiscaler.h). Sections and keys case ignored, `;`/`#` comment lines, the last key wins.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct OptiScalerIni {
    /// `[Menu] OverlayMenu`: None for auto (OptiScaler's default: on).
    pub overlay_menu: Option<bool>,
    /// `[FrameGen] FGInput` and `FGOutput` both set to something other than nofg/auto: OptiScaler's frame generation is
    /// made with the game's device (its nightly builds since October 2026, with its menu on or off; 0.9.5 has none for
    /// Vulkan).
    /// An input without an output or the other way round makes none. `[FrameGen] Enabled` does not matter: it only
    /// switches frame generation while it runs, its own present queue and swapchain are there either way.
    pub frame_gen: bool,
}

impl OptiScalerIni {
    pub fn parse(text: &str) -> Self {
        let mut section = String::new();
        let (mut menu, mut input, mut output) = (None, String::new(), String::new());
        for line in text.split('\n') {
            let line = line.trim_start_matches('\u{feff}').trim();
            if line.is_empty() || line.starts_with(';') || line.starts_with('#') {
                continue;
            }
            if let Some(rest) = line.strip_prefix('[') {
                section = rest.split(']').next().unwrap_or("").trim().to_ascii_lowercase();
                continue;
            }
            let Some((key, value)) = line.split_once('=') else { continue };
            let (key, value) = (key.trim().to_ascii_lowercase(), value.trim().to_ascii_lowercase());
            match (section.as_str(), key.as_str()) {
                ("menu", "overlaymenu") => menu = match value.as_str() { "false" => Some(false), "true" => Some(true), _ => None },
                ("framegen", "fginput") => input = value,
                ("framegen", "fgoutput") => output = value,
                _ => {}
            }
        }
        let none = |v: &str| v.is_empty() || v == "auto" || v == "nofg";
        OptiScalerIni { overlay_menu: menu, frame_gen: !none(&input) && !none(&output) }
    }

    /// OptiScaler.ini in `dir` (any spelling of its name); the default settings when there is none, or when it is not a
    /// file or larger than [`OPTISCALER_INI_MAX`] (kiln.ui's limit: both then take OptiScaler's menu for on).
    pub fn read(dir: &Path) -> Self {
        std::fs::read_dir(dir)
            .into_iter()
            .flatten()
            .flatten()
            .find(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case("OptiScaler.ini"))
            .filter(|e| e.metadata().is_ok_and(|m| m.is_file() && m.len() <= OPTISCALER_INI_MAX))
            .and_then(|e| std::fs::read(e.path()).ok())
            .map(|b| Self::parse(&String::from_utf8_lossy(&b)))
            .unwrap_or_default()
    }

    /// Kiln's overlay draws next to OptiScaler: its own overlay menu is off and no frame generation is set, so it
    /// patches none of the game's presents or swapchains. Otherwise kiln.ui's drawing steps aside on its own (with frame
    /// generation the game's frames are presented from OptiScaler's own queue, where Kiln cannot draw).
    pub fn kiln_overlay_draws(&self) -> bool {
        self.overlay_menu == Some(false) && !self.frame_gen
    }
}

/// What a player can expect from Kiln's in-game overlay next to OptiScaler with these settings (the Play page's note).
pub fn optiscaler_overlay_note(ini: &OptiScalerIni) -> String {
    optiscaler_overlay_note_for(ini, false)
}

/// [`optiscaler_overlay_note`], with "Draw Kiln's overlay anyway" on or not (`anyway`: the game's kiln.json ui.overlay
/// "on", [`crate::game::overlay_anyway`]). On, Kiln does not step aside for OptiScaler's menu or frame generation
/// (0.2.0-dev.31.25): the note says so, the risk, and how to undo it.
pub fn optiscaler_overlay_note_for(ini: &OptiScalerIni, anyway: bool) -> String {
    if anyway && !ini.kiln_overlay_draws() {
        if ini.overlay_menu == Some(false) {
            return "\"Draw Kiln's overlay anyway\" is on (kiln.json ui.overlay \"on\"), so Kiln tries its in-game overlay although \
                    OptiScaler's frame generation is set in OptiScaler.ini (FGInput and FGOutput under [FrameGen]), at your own risk: the \
                    game's frames are then presented from OptiScaler's own queue, where Kiln cannot draw, so its windows can still go off \
                    during a session. If the game closes at start, switch it off in the launcher."
                .into();
        }
        return "\"Draw Kiln's overlay anyway\" is on (kiln.json ui.overlay \"on\"), so Kiln's in-game overlay draws although \
                OptiScaler's own menu is on (its default; both open with Insert), at your own risk. If the game closes at start, switch \
                it off in the launcher. For both without that risk, set OverlayMenu=false under [Menu] in OptiScaler.ini and leave \
                FGInput and FGOutput under [FrameGen] at auto."
            .into();
    }
    if ini.kiln_overlay_draws() {
        return "OptiScaler's own overlay menu is off in OptiScaler.ini (OverlayMenu=false) and no frame generation is set, so Kiln's \
                in-game overlay draws next to it."
            .into();
    }
    if ini.overlay_menu == Some(false) {
        return "Kiln's in-game overlay steps aside while OptiScaler's frame generation is set in OptiScaler.ini (FGInput and FGOutput \
                under [FrameGen]): the game's frames are then presented from OptiScaler's own queue, where Kiln cannot draw. Kiln's key \
                bindings and the Mods entry still work, Kiln's windows and Mods page don't show. For Kiln's overlay, set FGInput and \
                FGOutput to auto (frame generation off, upscaling stays), or, at your own risk, switch on \"Draw Kiln's overlay anyway\" \
                in the launcher to try both (kiln.json ui.overlay \"on\")."
            .into();
    }
    "Kiln's in-game overlay steps aside while OptiScaler's own menu is on (its default; both open with Insert): Kiln's key \
     bindings and the Mods entry still work, Kiln's windows and Mods page don't show. For Kiln's overlay, set OverlayMenu=false \
     under [Menu] in OptiScaler.ini and leave FGInput and FGOutput under [FrameGen] at auto (OptiScaler's menu and frame \
     generation off, its upscaling on), or, at your own risk, switch on \"Draw Kiln's overlay anyway\" in the launcher to try \
     both (kiln.json ui.overlay \"on\")."
        .into()
}

/// True for a name OptiScaler's DLL goes by: one of [`OPTISCALER_NAMES`], or `OptiScaler*.dll` / `OptiScaler*.asi` as it
/// ships (case ignored).
pub fn is_optiscaler_name(file_name: &str) -> bool {
    let low = file_name.to_ascii_lowercase();
    OPTISCALER_NAMES.contains(&low.as_str()) || (low.starts_with("optiscaler") && (low.ends_with(".dll") || low.ends_with(".asi")))
}

/// True for one of [`PROXY_NAMES`] (case ignored).
pub fn is_proxy_name(file_name: &str) -> bool {
    PROXY_NAMES.iter().any(|n| n.eq_ignore_ascii_case(file_name))
}

/// A mod engine, loader or tool that lives next to the game.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum Engine {
    Kiln,
    Emf,
    #[serde(rename = "shroudforge")]
    ShroudForge,
    Eml,
    #[serde(rename = "eml-r")]
    EmlR,
    Set,
    Enshwick,
    Greeneye,
    Shroudtopia,
    Flame,
    Shroudlink,
    Ember,
    /// AndyPimms' Enshrouded ModLoader (github.com/aebischer/Enshrouded-ModLoader): its dinput8.dll runs packages with a
    /// .dll.mod manifest (CarryOn, Belt Lantern). Kiln runs those packages itself (kiln-dllmod); its dinput8.dll stays a
    /// DLL mod Kiln chain-loads when a player adds it (kiln-dllmod then steps aside).
    Dllmod,
    ModLoaderProxy,
    UltimateAsiLoader,
    Aldrich,
    LiveMap,
    SharedXp,
    #[serde(rename = "reshade")]
    ReShade,
    ChainLoader,
    /// OptiScaler (github.com/optiscaler/OptiScaler): an upscaler and frame generation tool under one of its own proxy
    /// names ([`OPTISCALER_NAMES`]). Serialized by its name ("optiscaler"), like every variant: the position is no contract.
    #[serde(rename = "optiscaler")]
    OptiScaler,
    NativeFolders,
}

/// What Kiln knows about one engine.
#[derive(Debug, Clone, Copy)]
pub struct EngineInfo {
    pub engine: Engine,
    /// Short file-name word (`kiln/chain/<word>-dinput8.dll`), as in EMF's known_tools.txt where it has one.
    pub word: &'static str,
    /// The name players see.
    pub name: &'static str,
    /// The proxy names its loader uses.
    pub proxies: &'static [&'static str],
    /// Exports that identify its loader DLL.
    pub exports: &'static [&'static str],
    /// Texts inside its loader DLL, lower case (matched as ASCII or UTF-16LE, case ignored).
    pub texts: &'static [&'static str],
    /// What it is, for a player (one short phrase).
    pub what: &'static str,
}

/// In priority order: the first engine whose marker a DLL has wins (ShroudForge's DLLs carry EML's text too, EMF's
/// loader carries ShroudForge's export name, many loaders mention `dinput8-chain.ini`).
pub const ENGINES: &[EngineInfo] = &[
    EngineInfo { engine: Engine::Emf, word: "emf", name: "EMF", proxies: &["dinput8.dll"],
        exports: &["emf_loader_identity", "emf_loader_play_once", "emf_core_start"], texts: &["emf-loader-7d3c9f"],
        what: "the Enshrouded Modding Framework" },
    // EML-R's proxy names its config or runtime and can also contain the broader ShroudForge and EML texts.
    EngineInfo { engine: Engine::EmlR, word: "eml-r", name: "Enshrouded Mod Loader - Revamped", proxies: &["dbghelp.dll"],
        exports: &[], texts: &["eml-r.json", "eml_r.dll"], what: "a DLL and Lua mod loader" },
    // ShroudForge's own files (its source, 1.0.0 to 1.8.0): dinput8.dll, winmm.dll and both runtimes by their exports,
    // dbghelp.dll (and dinput8.dll before its export) by the paths mod-loader-bridge reads. The word alone is no marker:
    // DLL mods name ShroudForge too (Loot Rarity Leveler's standalone dinput8.dll was refused as its loader).
    EngineInfo { engine: Engine::ShroudForge, word: "shroudforge", name: "ShroudForge",
        proxies: &["dinput8.dll", "dbghelp.dll", "winmm.dll"],
        exports: &["ShroudforgeSetDinput8Provider", "ShroudforgeStop", "shroudforge_create", "KfcRuntimeInitialize"],
        texts: &crate::pe::SHROUDFORGE_MARKERS, what: "a Lua mod loader" },
    EngineInfo { engine: Engine::Eml, word: "eml", name: "EML (Enshrouded Mod Loader)", proxies: &["dbghelp.dll", "dinput8.dll"],
        exports: &[], texts: &["eml_log_file_path"], what: "a data mod loader" },
    EngineInfo { engine: Engine::Set, word: "set", name: "Shrouded Engine Tweaks", proxies: &["powrprof.dll"],
        exports: &[], texts: &["shrouded_engine_tweaks"], what: "a Lua and overlay mod loader" },
    EngineInfo { engine: Engine::Enshwick, word: "enshwick", name: "Enshwick", proxies: &["powrprof.dll"],
        exports: &[], texts: &["enshwick"], what: "a mod framework" },
    EngineInfo { engine: Engine::Greeneye, word: "greeneye", name: "Greeneye Loader",
        proxies: &["dbgcore.dll", "umpdc.dll", "cfgmgr32.dll"], exports: &[], texts: &["greeneye"],
        what: "a DLL mod loader" },
    EngineInfo { engine: Engine::Shroudtopia, word: "shroudtopia", name: "Shroudtopia", proxies: &["winmm.dll"],
        exports: &[], texts: &["shroudtopia"], what: "a DLL mod loader (also its Shroudweave fork)" },
    EngineInfo { engine: Engine::Flame, word: "flame", name: "Flame", proxies: &["dinput8.dll", "powrprof.dll"],
        exports: &[], texts: &["flamestartruntime", "flame.json"], what: "Creative Mode's loader" },
    // shroudlink 0.8 (github.com/bjck/shroudlink, MIT): the server proxy renames Steam's DLL to steam_api64_o.dll and
    // logs to shroudlink.log (mod/server/src/steam_proxy.rs, lib.rs)
    EngineInfo { engine: Engine::Shroudlink, word: "shroudlink", name: "shroudlink", proxies: &["steam_api64.dll", "dinput8.dll"],
        exports: &[], texts: &["shroudlink", "steam_api64_o.dll", "shroudlink.log"], what: "a server mod framework" },
    // Ember has no loader release: its ember-loader crate holds no identifying string yet, so the crate name (in Rust's
    // panic paths) stays the marker until a release shows better ones
    EngineInfo { engine: Engine::Ember, word: "ember", name: "Ember (server SDK)",
        proxies: &["powrprof.dll", "iphlpapi.dll", "dbghelp.dll"], exports: &[], texts: &["ember-loader", "ember_loader"],
        what: "a server mod framework" },
    // AndyPimms' loader names its world profile files' header (ENSHROUDED_MODS_V1) and logs to ModLoader/mod-loader.log
    EngineInfo { engine: Engine::Dllmod, word: "enshrouded-modloader", name: "Enshrouded ModLoader", proxies: &["dinput8.dll"],
        exports: &[], texts: &["enshrouded_mods_v1"], what: "a DLL mod loader (CarryOn, Belt Lantern)" },
    EngineInfo { engine: Engine::ModLoaderProxy, word: "modloader-proxy", name: "ModLoader Proxy",
        proxies: &["dinput8.dll", "powrprof.dll"], exports: &[], texts: &["modloader-proxy.dll", "chainloader.ini"],
        what: "a DLL chain loader" },
    EngineInfo { engine: Engine::UltimateAsiLoader, word: "ultimate-asi-loader", name: "Ultimate ASI Loader",
        proxies: &["dinput8.dll", "xinput9_1_0.dll", "version.dll", "dxgi.dll", "winmm.dll"],
        exports: &["IsUltimateASILoader"], texts: &["isultimateasiloader"], what: "an .asi plugin loader" },
    EngineInfo { engine: Engine::Aldrich, word: "aldrich-modmenu", name: "Aldrich Mod Menu", proxies: &["dinput8.dll"],
        exports: &[], texts: &["aldrich"], what: "a mod menu" },
    EngineInfo { engine: Engine::LiveMap, word: "livemap", name: "Live Map", proxies: &["iphlpapi.dll"],
        exports: &[], texts: &["livemap.ini"], what: "a stand-alone server mod" },
    EngineInfo { engine: Engine::SharedXp, word: "shared-xp", name: "Shared XP", proxies: &["powrprof.dll"],
        exports: &[], texts: &["xpshare.ini"], what: "a stand-alone server mod" },
    // OptiScaler's DLL reads its own OptiScaler.ini and can load ReShade itself, so it carries ReShade's word too: it
    // comes before ReShade. Its proxy names include winmm.dll and version.dll, which other loaders use as well: only
    // its texts make a DLL OptiScaler, never the name.
    // `proxies`: its names that are in PROXY_NAMES; all of them are OPTISCALER_NAMES.
    EngineInfo { engine: Engine::OptiScaler, word: "optiscaler", name: "OptiScaler",
        proxies: &["dxgi.dll", "winmm.dll", "version.dll", "dbghelp.dll"],
        exports: &[], texts: &["optiscaler.ini", "optiscaler.log"], what: "an upscaler and frame generation tool" },
    EngineInfo { engine: Engine::ReShade, word: "reshade", name: "ReShade", proxies: &["dxgi.dll"],
        exports: &[], texts: &["reshade"], what: "a graphics post-processing tool" },
    EngineInfo { engine: Engine::ChainLoader, word: "chain-loader", name: "a dinput8-chain.ini chain loader", proxies: &["dinput8.dll"],
        exports: &[], texts: &["dinput8-chain.ini"], what: "a DLL chain loader (XHL-Core, Auto Loot Plus and others)" },
    // CharosDX's loader (github.com/CharosDX/sparkworks-enhanced src/dinput8_proxy.c, MIT; the same file ships with
    // Cross-Base Storage and Craft From Stations): in DllMain it LoadLibrary's every <game>\mods\<mod>\native\*.dll and
    // logs to native-loader.log there. Kiln imports those mod folders as native mods (library::native_folder_dlls).
    EngineInfo { engine: Engine::NativeFolders, word: "native-folders", name: "CharosDX's DLL mod loader",
        proxies: &["dinput8.dll"], exports: &[], texts: &["native-loader.log"],
        what: "a DLL mod loader (Sparkworks Enhanced, Cross-Base Storage, Craft From Stations)" },
];

const KILN_INFO: EngineInfo = EngineInfo { engine: Engine::Kiln, word: "kiln", name: "Kiln", proxies: &["dinput8.dll"],
    exports: &["KilnProxyInfo"], texts: &[], what: "this mod loader" };

/// The table row of an engine.
pub fn info(engine: Engine) -> &'static EngineInfo {
    ENGINES.iter().find(|i| i.engine == engine).unwrap_or(&KILN_INFO)
}

impl Engine {
    pub fn name(self) -> &'static str {
        info(self).name
    }

    /// The proxy classification of this engine's loader.
    pub fn proxy_kind(self) -> ProxyKind {
        match self {
            Engine::Kiln => ProxyKind::Kiln,
            Engine::Emf => ProxyKind::Emf,
            Engine::ShroudForge => ProxyKind::ShroudForge,
            Engine::Eml => ProxyKind::Eml,
            Engine::EmlR => ProxyKind::EmlR,
            Engine::Set => ProxyKind::Set,
            Engine::Enshwick => ProxyKind::Enshwick,
            Engine::Greeneye => ProxyKind::Greeneye,
            Engine::Shroudtopia => ProxyKind::Shroudtopia,
            Engine::Flame => ProxyKind::Flame,
            Engine::Shroudlink => ProxyKind::Shroudlink,
            Engine::Ember => ProxyKind::Ember,
            Engine::Dllmod => ProxyKind::Dllmod,
            Engine::ModLoaderProxy => ProxyKind::ModLoaderProxy,
            Engine::UltimateAsiLoader => ProxyKind::UltimateAsiLoader,
            Engine::Aldrich => ProxyKind::Aldrich,
            Engine::LiveMap => ProxyKind::LiveMap,
            Engine::SharedXp => ProxyKind::SharedXp,
            Engine::ReShade => ProxyKind::ReShade,
            Engine::ChainLoader => ProxyKind::ChainLoader,
            Engine::OptiScaler => ProxyKind::OptiScaler,
            Engine::NativeFolders => ProxyKind::NativeFolders,
        }
    }

    /// The engine of a proxy classification (None for none, unknown, not a DLL).
    pub fn of_proxy(kind: ProxyKind) -> Option<Engine> {
        std::iter::once(Engine::Kiln).chain(ENGINES.iter().map(|i| i.engine)).find(|e| e.proxy_kind() == kind)
    }
}

// ---- markers ----

/// Positions of `needles` in `hay`, case ignored (ASCII). One pass: needles are grouped by their first byte.
fn find_any(hay_lower: &[u8], needles: &[Vec<u8>]) -> Vec<bool> {
    let mut found = vec![false; needles.len()];
    let mut by_first: [Vec<usize>; 256] = std::array::from_fn(|_| Vec::new());
    for (i, n) in needles.iter().enumerate() {
        if let Some(&f) = n.first() {
            by_first[f as usize].push(i);
        }
    }
    let mut left = needles.iter().filter(|n| !n.is_empty()).count();
    for at in 0..hay_lower.len() {
        let candidates = &by_first[hay_lower[at] as usize];
        if candidates.is_empty() {
            continue;
        }
        for &i in candidates {
            if !found[i] && hay_lower[at..].starts_with(&needles[i]) {
                found[i] = true;
                left -= 1;
            }
        }
        if left == 0 {
            break;
        }
    }
    found
}

fn utf16(s: &str) -> Vec<u8> {
    s.encode_utf16().flat_map(|c| c.to_le_bytes()).collect()
}

/// The engine whose markers a DLL has (its export names, or a text inside it), in [`ENGINES`] order, with the marker
/// that matched. Kiln's own markers are `pe`'s business and are not looked at here.
pub fn classify_markers(bytes: &[u8], exports: &[String]) -> Option<(Engine, String)> {
    let lower: Vec<u8> = bytes.iter().map(|b| b.to_ascii_lowercase()).collect();
    let mut needles: Vec<Vec<u8>> = Vec::new();
    let mut owners: Vec<(usize, String)> = Vec::new();
    for (row, e) in ENGINES.iter().enumerate() {
        for t in e.texts {
            needles.push(t.as_bytes().to_vec());
            owners.push((row, format!("text {t}")));
            needles.push(utf16(t));
            owners.push((row, format!("UTF-16 text {t}")));
        }
    }
    let found = find_any(&lower, &needles);
    for (row, e) in ENGINES.iter().enumerate() {
        if let Some(x) = e.exports.iter().find(|x| exports.iter().any(|have| have == *x)) {
            return Some((e.engine, format!("export {x}")));
        }
        if let Some(i) = owners.iter().enumerate().position(|(i, (r, _))| *r == row && found[i]) {
            return Some((e.engine, owners[i].1.clone()));
        }
    }
    None
}

/// One DLL under a proxy name next to the game.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ProxySlot {
    /// The file name as it is on disk.
    pub name: String,
    pub class: ProxyClass,
}

/// Every file next to the game whose name is a proxy name (case ignored), classified, in [`PROXY_NAMES`] order.
pub fn scan_proxies(game_dir: &Path) -> Vec<ProxySlot> {
    let mut found: Vec<(usize, String)> = std::fs::read_dir(game_dir)
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.file_type().is_ok_and(|t| t.is_file()))
        .filter_map(|e| {
            let n = e.file_name().to_string_lossy().into_owned();
            PROXY_NAMES.iter().position(|p| p.eq_ignore_ascii_case(&n)).map(|i| (i, n))
        })
        .collect();
    found.sort();
    found
        .into_iter()
        .filter_map(|(_, name)| {
            let class = crate::pe::classify_proxy(&game_dir.join(&name)).ok()?;
            Some(ProxySlot { name, class })
        })
        .collect()
}

/// The files directly in the game folder that could be OptiScaler by name ([`is_optiscaler_name`]), sorted.
fn optiscaler_candidates(game_dir: &Path) -> Vec<String> {
    let mut names: Vec<String> = std::fs::read_dir(game_dir)
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.file_type().is_ok_and(|t| t.is_file()))
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| is_optiscaler_name(n))
        .collect();
    names.sort();
    names
}

/// Whether the file `name` in `game_dir` is OptiScaler by its contents.
fn is_optiscaler_file(game_dir: &Path, name: &str) -> bool {
    crate::pe::classify_proxy(&game_dir.join(name)).is_ok_and(|c| c.kind == ProxyKind::OptiScaler)
}

/// OptiScaler installed in a game folder: the DLL whose contents say it is OptiScaler, under one of its names directly
/// in the folder ([`OPTISCALER_NAMES`], `OptiScaler*.dll`, `OptiScaler*.asi`). Its OptiScaler.ini alone (left behind by
/// an uninstall) is not OptiScaler. None when there is none. The first of [`optiscalers_in`].
pub fn optiscaler_in(game_dir: &Path) -> Option<String> {
    optiscaler_candidates(game_dir).into_iter().find(|n| is_optiscaler_file(game_dir, n))
}

/// Every OptiScaler in a game folder, each file named, sorted: the same rule as [`optiscaler_in`], which stops at the
/// first. More than one means OptiScaler is installed more than once (a copy under `dxgi.dll` and another under
/// `version.dll`: the game loads both).
pub fn optiscalers_in(game_dir: &Path) -> Vec<String> {
    optiscaler_candidates(game_dir).into_iter().filter(|n| is_optiscaler_file(game_dir, n)).collect()
}

// ---- what a player reads ----

/// "<what it is>: <why it cannot load yet>" for an engine's mod (no final period: the launcher adds one).
pub fn mod_reason(engine: Engine, what: &str) -> String {
    let n = engine.name();
    let a = if n.starts_with(['A', 'E', 'I', 'O', 'U']) { "an" } else { "a" };
    match loader_for(engine_kind(engine)) {
        // Ember has published no mod ABI: the Library holds its mods, kiln-ember finds and reports them, none runs yet
        Some(loader) if engine == Engine::Ember => format!(
            "{what}: {a} {n} mod (Library importer: {}). It doesn't run yet: Ember has not published its mod ABI, so kiln-ember only finds and reports it",
            loader.name
        ),
        Some(loader) => format!("{what}: {a} {n} mod (Library importer: {})", loader.name),
        None => format!("{what}: {a} {n} mod. Kiln can't import {n} mods into the Library yet; no importer is registered"),
    }
}

/// The engine's name as a sentence uses it: "EML", "Ember", "Greeneye" (no parenthesis, no "Loader").
pub fn short_name(engine: Engine) -> &'static str {
    let n = engine.name();
    let n = n.split(" (").next().unwrap_or(n);
    n.strip_suffix(" Loader").unwrap_or(n)
}

/// Engines whose mods Kiln runs itself (a plugin per engine): their own loader in a package is not needed.
pub fn kiln_runs(engine: Engine) -> bool {
    matches!(engine, Engine::Emf | Engine::Eml | Engine::ShroudForge | Engine::Set | Engine::Greeneye | Engine::Flame
        | Engine::Shroudtopia | Engine::Enshwick | Engine::Shroudlink | Engine::Ember | Engine::Dllmod)
}

/// The engine whose own loader is a DLL directly in `dir`, when Kiln runs that engine's mods itself ([`kiln_runs`]): a
/// native mod folder holding SET's `powrprof.dll` or EML's `dbghelp.dll` (imported before the Library recognised
/// loaders, or added by hand). Loaded by Kiln, it makes that engine's plugin stand aside. Returns the file name too.
pub fn own_loader_in(dir: &Path) -> Option<(Engine, String)> {
    dlls_in(dir).into_iter().find_map(|dll| {
        let class = crate::pe::classify_proxy(&dll).ok()?;
        let engine = Engine::of_proxy(class.kind).filter(|e| *e != Engine::Kiln && kiln_runs(*e))?;
        // shroudlink's client addon is a mod of its own, not the loader (detect_dll's rule)
        if engine == Engine::Shroudlink && shroudlink_addon_at(&dll) { return None; }
        Some((engine, dll.file_name()?.to_string_lossy().into_owned()))
    })
}

/// Loaders of DLL mods that Kiln does itself (it chains DLLs and reads `dinput8-chain.ini`).
fn is_chain_loader(engine: Engine) -> bool {
    matches!(engine, Engine::ChainLoader | Engine::ModLoaderProxy | Engine::NativeFolders)
}

/// A loader in a package that is only worth a line of information: the player has nothing to do.
pub fn loader_is_note(engine: Engine) -> bool {
    kiln_runs(engine) || is_chain_loader(engine)
}

/// A tool that runs on its own next to Kiln (not a loader of mods): a package built around it is left out whole,
/// with one reason, instead of importing its helper DLLs one by one.
pub fn is_standalone_tool(engine: Engine) -> bool {
    matches!(engine, Engine::Aldrich | Engine::LiveMap | Engine::SharedXp | Engine::ReShade | Engine::OptiScaler)
}

/// Why a loader or tool DLL is not imported as a mod: one short sentence, with what to do when the player has to
/// do something. [`loader_is_note`] engines give information ("not needed"), the others a reason to act on.
pub fn loader_reason(engine: Engine, file: &str) -> String {
    let n = engine.name();
    let short = short_name(engine);
    // A loader or tool shipped under Kiln's own proxy name: "copy it into the game folder" would replace Kiln's
    // dinput8.dll (0.2.0-dev.29 told a player to do that for Ultimate ASI Loader). The supported way is a chain entry.
    let kilns_name = info(Engine::Kiln).proxies.iter().any(|p| file.eq_ignore_ascii_case(p));
    if kilns_name && engine != Engine::Kiln && !loader_is_note(engine) {
        return match engine {
            Engine::UltimateAsiLoader => format!("{file} is {n}: don't copy it over Kiln's own dinput8.dll; name it \
                xinput9_1_0.dll and list that in dinput8-chain.ini (Kiln wiki)"),
            _ => format!("{file} is {n}: don't copy it over Kiln's own dinput8.dll; give it another name and list it in \
                dinput8-chain.ini (Kiln wiki)"),
        };
    }
    match engine {
        Engine::Kiln => format!("{file} is Kiln's own loader: install or update Kiln on the Runtime page instead of adding it as a mod"),
        Engine::Ember => "Ember's own loader is in this package: not needed, and Kiln can't run Ember mods yet".to_string(),
        e if kiln_runs(e) => format!("{short}'s own loader is in this package: not needed, Kiln runs {short} mods"),
        Engine::ChainLoader | Engine::ModLoaderProxy => format!("{file} is {n}: not needed, Kiln loads DLL mods itself"),
        Engine::NativeFolders => format!("{file} is {n}: not needed, Kiln loads the DLLs in each mods\\<mod>\\native folder itself"),
        Engine::LiveMap | Engine::SharedXp => format!(
            "{file} is {n}, a stand-alone server mod: Kiln doesn't manage it, copy it into the server folder yourself"
        ),
        Engine::ReShade => format!("{file} is ReShade, which runs on its own next to Kiln: Kiln doesn't manage it, copy it into the Enshrouded folder yourself"),
        // one sentence (the Library's rule); what it means for Kiln's overlay is on the Play page (game::graphics_tools)
        Engine::OptiScaler => format!("{file} is OptiScaler, which runs on its own next to Kiln: Kiln doesn't manage it, copy it into the Enshrouded folder yourself"),
        // its download is a dinput8.dll: copied into the game folder by hand it would replace Kiln's proxy
        Engine::UltimateAsiLoader => format!("{file} is Ultimate ASI Loader: add it to the Library and Kiln puts it next to the game as {} \
            (never as dinput8.dll, that is Kiln's)", crate::game_files::UAL_FILE),
        Engine::Aldrich => format!("{file} is {n}, which runs on its own from the Enshrouded folder: Kiln doesn't manage it, copy its files there yourself"),
        _ => format!("{file} is {n}, {}: Kiln doesn't manage it, copy it into the Enshrouded folder yourself", info(engine).what),
    }
}

// ---- modified EML loaders ----

/// The source files of EML 0.2.0's `mod-loader-runtime` crate: a stub (`loader_attach` only logs "Attaching runtime
/// loader"). A build whose panic and log locations name another file of that crate carries code of its own there.
const EML_STOCK_RUNTIME_FILES: [&str; 2] = ["lib.rs", "log.rs"];

/// Texts of known EML rebuilds' own code, and what that code does for a player. "Put Away Your Weapon" (Nexus 371,
/// `holster-toggle`) ships EML's dbghelp.dll rebuilt with a native layer (crates\mod-loader-runtime\src\native\):
/// a thread `m182-holster` that, on a key, rewrites weapon poses in the game's memory from the map its Lua part
/// exports, a PvP patch of the game's isEnemy/isFriend checks, and a stance dump key (analysis 2026-11-17,
/// dev29/out/holster/REPORT.md).
const EML_EXTRA_TEXTS: [(&str, &str); 3] = [
    ("m182-holster", "a weapon holster hotkey"),
    ("isEnemy(values)", "a PvP patch of the game's faction checks"),
    ("m182-stancedump", "a stance dump key"),
];

/// Settings files known EML rebuilds read next to the game, named in what Kiln tells the player.
pub const EML_EXTRA_SETTINGS: [&str; 1] = ["m182_native.json"];

/// What a modified EML loader carries besides EML.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EmlExtras {
    /// What that code does, where Kiln recognises it; empty for code Kiln does not know.
    pub features: Vec<&'static str>,
    /// The settings file it reads next to the game, when Kiln knows it.
    pub settings: Option<&'static str>,
    /// What gave it away: a source file of its own (`mod-loader-runtime\src\native\mod.rs`) or a known text.
    pub evidence: String,
}

impl EmlExtras {
    /// "a weapon holster hotkey and a PvP patch of the game's faction checks; settings in m182_native.json", or
    /// "code Kiln does not recognise".
    pub fn what(&self) -> String {
        let mut s = match self.features.as_slice() {
            [] => "code Kiln does not recognise".to_string(),
            [one] => one.to_string(),
            [first @ .., last] => format!("{} and {last}", first.join(", ")),
        };
        if let Some(f) = self.settings {
            s += &format!("; settings in {f}");
        }
        s
    }
}

/// The source files of `mod-loader-runtime` a build names (`native\holster.rs`), from its panic and log locations.
fn runtime_sources(bytes: &[u8]) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for prefix in [b"mod-loader-runtime\\src\\".as_slice(), b"mod-loader-runtime/src/".as_slice()] {
        let mut from = 0;
        while let Some(at) = crate::pe::contains(&bytes[from..], prefix) {
            let start = from + at + prefix.len();
            let rest = &bytes[start..bytes.len().min(start + 96)];
            let n = rest.iter().take_while(|c| c.is_ascii_alphanumeric() || matches!(c, b'_' | b'-' | b'.' | b'\\' | b'/')).count();
            let name = String::from_utf8_lossy(&rest[..n]);
            if let Some(end) = name.find(".rs") {
                let file = name[..end + 3].replace('/', "\\");
                if !out.contains(&file) { out.push(file); }
            }
            from = start;
        }
    }
    out
}

/// The code a DLL with EML's marker carries besides EML (None: a stock EML build, as far as Kiln can tell). Only
/// meaningful for a DLL [`classify_markers`] calls EML's.
pub fn eml_loader_extras(bytes: &[u8]) -> Option<EmlExtras> {
    let own = runtime_sources(bytes).into_iter().find(|f| !EML_STOCK_RUNTIME_FILES.contains(&f.as_str()));
    let features: Vec<&'static str> = EML_EXTRA_TEXTS.iter()
        .filter(|(t, _)| crate::pe::contains(bytes, t.as_bytes()).is_some()).map(|(_, f)| *f).collect();
    if own.is_none() && features.is_empty() {
        return None;
    }
    let settings = EML_EXTRA_SETTINGS.iter().copied().find(|s| crate::pe::contains(bytes, s.as_bytes()).is_some());
    let evidence = match own {
        Some(f) => format!("mod-loader-runtime\\src\\{f}"),
        None => EML_EXTRA_TEXTS.iter().find(|(_, f)| features.contains(f)).map(|(t, _)| format!("text {t}")).unwrap_or_default(),
    };
    Some(EmlExtras { features, settings, evidence })
}

/// The Library's line for a modified EML loader in a package (`what`: [`EmlExtras::what`]). Never "not needed": Kiln
/// runs the package's EML mods, but not the loader's own code.
pub fn modified_eml_reason(file: &str, what: &str) -> String {
    format!("{file} is a modified EML loader with code of its own ({what}). Kiln runs the EML mods of this package, but not \
        that code: it runs only when this file is the game's EML loader in place of Kiln's EML support (Kiln wiki: EML, \
        modified loaders). Not added to the Library")
}

/// What an EML mod imported with a modified EML loader beside it says about itself: which part runs under Kiln.
pub fn eml_partial_note(file: &str, what: &str) -> String {
    format!("part of this mod is in {file}, a modified EML loader with code of its own ({what}). Kiln runs the mod's EML \
        part (its game data), not that code, so what the code does (such as a hotkey) does not work under Kiln")
}

/// A modified EML loader directly in `dir` (file name, [`EmlExtras::what`]), the first by name.
pub fn modified_eml_in(dir: &Path) -> Option<(String, String)> {
    dlls_in(dir).into_iter().find_map(|dll| {
        let class = crate::pe::classify_proxy(&dll).ok()?;
        let what = class.modified.filter(|_| class.kind == ProxyKind::Eml)?;
        Some((dll.file_name()?.to_string_lossy().into_owned(), what))
    })
}

// ---- Library detection ----

/// Mod-DLL exports of other engines (a mod, not a loader).
const GREENEYE_MOD_EXPORT: &str = "GreeneyeModStart";
const ENSHWICK_MOD_EXPORTS: [&str; 3] = ["enshwick_mod_abi", "enshwick_mod_query", "enshwick_mod_init"];
const SHROUDTOPIA_MOD_EXPORT: &str = "CreateModInstance";
const FLAME_MOD_EXPORT: &str = "FlameStartRuntime";
/// shroudlink's mod DLLs (its server looks for `shroudlink_mod_v2`, then `_v1`).
const SHROUDLINK_MOD_EXPORTS: [&str; 2] = ["shroudlink_mod_v2", "shroudlink_mod_v1"];

/// EMF's own DLLs beside its loader in `<game>/emf/` (EMF scripts/package.ps1), by their exports, with what each is:
/// its core (`emf_core.dll`: `emf_core_start`, which the loader calls, and its console's Vulkan layer), its builder of
/// EML content (`emf_content.dll`) and its frame-time recorder (`emf_frametime.dll`, a Vulkan layer). They are EMF, not
/// mods: Kiln's EMF support runs EMF's mods.
const EMF_OWN_FILES: [(&str, &str); 4] = [("emf_core_start", "its core"), ("emf_vk_negotiate", "its core"),
    ("emf_content_abi", "its builder of EML content"), ("emf_ft_negotiate", "its frame-time recorder")];

/// shroudlink's client addon: its `dinput8.dll` draws the in-game MODS tab, the chest search and the slot locks. It
/// is a mod of its own, not a loader Kiln replaces: kiln-shroudlink is shroudlink's server core, and the addon is what
/// shows that core's windows. The core is told apart by the export `CrashHandlerFactory` (it also runs as
/// crashhandler64.dll) or by naming Steam's renamed DLL (it is the server's Steam proxy). `file`: the file name, also
/// a chained one (`shroudlink-dinput8.dll`).
pub fn is_shroudlink_addon(file: &str, bytes: &[u8], exports: &[String]) -> bool {
    let has = |e: &str| exports.iter().any(|x| x == e);
    let lower: Vec<u8> = bytes.iter().map(|b| b.to_ascii_lowercase()).collect();
    let names = |t: &str| find_any(&lower, &[t.as_bytes().to_vec(), utf16(t)]).iter().any(|f| *f);
    file.to_ascii_lowercase().ends_with("dinput8.dll") && has("DirectInput8Create") && !has("CrashHandlerFactory")
        && names("shroudlink") && !names("steam_api64_o.dll")
}

/// The file name shroudlink's client addon loads its core from, in the game folder (its singleplayer mode).
pub const SHROUDLINK_CORE: &str = "shroudlink_core.dll";

/// shroudlink's own server core as the client addon loads it (`shroudlink_core.dll` next to the game), by the rule
/// kiln-shroudlink steps aside by (native/plugins/shroudlink/upstream/server/src/kiln.rs `is_core_image`): that file
/// name, or the core's export pair `CrashHandlerFactory` + `DirectInput8Create`, together with the core's own texts.
pub fn shroudlink_core_at(path: &Path) -> bool {
    let Ok(bytes) = std::fs::read(path) else { return false };
    let Ok(pe) = crate::pe::parse(&bytes) else { return false };
    let has = |e: &str| pe.exports.iter().any(|x| x == e);
    let named = path.file_name().is_some_and(|n| n.to_string_lossy().eq_ignore_ascii_case(SHROUDLINK_CORE));
    crate::pe::is_pe64_dll(&bytes) && (named || (has("CrashHandlerFactory") && has("DirectInput8Create")))
        && [b"shroudlink server ".as_slice(), b"chestsort_server_".as_slice()].iter().all(|s| crate::pe::contains(&bytes, s).is_some())
}

/// [`is_shroudlink_addon`] for a file on disk (false when it cannot be read).
pub fn shroudlink_addon_at(path: &Path) -> bool {
    let Ok(bytes) = std::fs::read(path) else { return false };
    let Ok(pe) = crate::pe::parse(&bytes) else { return false };
    let file = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    is_shroudlink_addon(&file, &bytes, &pe.exports)
}

fn detected(kind: DetectKind, engine: Option<Engine>, path: &Path, reason: String) -> Detected {
    let name = path.file_name().map(|n| n.to_string_lossy().into_owned());
    Detected {
        kind,
        path: path.display().to_string(),
        id: name.as_deref().map(crate::library::id_from_name),
        version: None,
        name,
        reason,
        items: vec![], asi_omit: vec![],
        engine,
    }
}

/// A DLL made for another engine, or another engine's loader (None: Kiln's own rules decide). `exports` are the DLL's,
/// `bytes` its content. Kiln plugins and EMF mod DLLs are recognised by the caller first.
pub fn detect_dll(path: &Path, bytes: &[u8], exports: &[String]) -> Option<Detected> {
    if !crate::pe::is_pe64_dll(bytes) { return None; }
    let has = |e: &str| exports.iter().any(|x| x == e);
    let file = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    // EMF's own files beside its loader (its download's game/emf/): left out as its loader is, never plain DLL mods
    if let Some((_, what)) = EMF_OWN_FILES.iter().find(|(e, _)| has(e)) {
        return Some(detected(DetectKind::Proxy, Some(Engine::Emf), path,
            format!("{file} is part of EMF itself ({what}): not needed, Kiln runs EMF mods")));
    }
    let mod_dll = |engine: Engine| Some(detected(engine_kind(engine), Some(engine), path, mod_reason(engine, &file)));
    if has(GREENEYE_MOD_EXPORT) {
        return mod_dll(Engine::Greeneye);
    }
    if ENSHWICK_MOD_EXPORTS.iter().any(|e| has(e)) {
        return mod_dll(Engine::Enshwick);
    }
    if has(FLAME_MOD_EXPORT) {
        return mod_dll(Engine::Flame);
    }
    if has(SHROUDTOPIA_MOD_EXPORT) {
        return mod_dll(Engine::Shroudtopia);
    }
    if SHROUDLINK_MOD_EXPORTS.iter().any(|e| has(e)) {
        return mod_dll(Engine::Shroudlink);
    }
    if file.eq_ignore_ascii_case("shroudlink_core.dll") && has("CrashHandlerFactory") && has("DirectInput8Create")
        && bytes.windows(b"chestsort_server_".len()).any(|part| part == b"chestsort_server_")
    {
        return Some(detected(DetectKind::Proxy, Some(Engine::Shroudlink), path, loader_reason(Engine::Shroudlink, &file)));
    }
    let class = crate::pe::classify_bytes(bytes);
    let engine = Engine::of_proxy(class.kind).filter(|e| *e != Engine::Kiln)?; // Kiln's own proxy: library's rule
    // Enshrouded ModLoader's own dinput8.dll keeps Kiln's own rules (a DLL mod Kiln chain-loads, as before kiln-dllmod):
    // a player who wants its MODS page adds it, and kiln-dllmod steps aside while it runs
    if engine == Engine::Dllmod {
        return None;
    }
    // a modified EML loader is left out with what it is and what does not run, never as "not needed" (Unknown: the
    // import skips it with that reason; detect_folder does not take its folder for an EML mod)
    if engine == Engine::Eml && let Some(what) = &class.modified {
        return Some(detected(DetectKind::Unknown, Some(engine), path, modified_eml_reason(&file, what)));
    }
    // a plain DLL that merely mentions "dinput8-chain.ini" or "reshade" keeps Kiln's own rules unless it is one by name
    if matches!(engine, Engine::ChainLoader | Engine::ReShade | Engine::Aldrich | Engine::NativeFolders) && !is_proxy_name(&file) {
        return None;
    }
    // OptiScaler: under one of its own names, or as it ships (OptiScaler.dll, renamed by its installer); a DLL that only
    // mentions OptiScaler.ini under another name keeps Kiln's own rules
    if engine == Engine::OptiScaler && !is_optiscaler_name(&file) {
        return None;
    }
    // shroudlink's client addon is a DLL mod (Kiln chains it), not a loader Kiln replaces
    if engine == Engine::Shroudlink && is_shroudlink_addon(&file, bytes, exports) {
        return None;
    }
    Some(detected(DetectKind::Proxy, Some(engine), path, loader_reason(engine, &file)))
}

/// A package folder for Enshrouded ModLoader (one or more DLLs with their `.dll.mod` manifest directly in it,
/// [`crate::dllmod::packages_in`]): one Library entry named after the folder (the loader's package id is the folder's name
/// and the DLL's), with the version of its first kind=mod package. A folder whose packages Kiln cannot run (a manifest
/// the format refuses, a mod without its export) is left out with the reason. None for any other folder.
pub fn dllmod_folder(dir: &Path) -> Option<Detected> {
    if crate::dllmod::packages_in(dir).is_empty() {
        return None;
    }
    let shown = dir.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let mut d = detected(DetectKind::Dllmod, Some(Engine::Dllmod), dir, String::new());
    match crate::dllmod::read_folder(dir) {
        Ok(f) => {
            d.version = f.mods.first().or(f.libraries.first()).map(|(_, m)| m.version.clone());
            d.reason = mod_reason(Engine::Dllmod, &shown);
            if f.mods.is_empty() {
                d.reason += " (library packages only: they load when a mod that requires them runs)";
            }
        }
        Err(e) => {
            d.kind = DetectKind::Unknown;
            d.reason = format!("{shown}: a package for Enshrouded ModLoader that Kiln cannot run: {e}");
        }
    }
    Some(d)
}

/// The Library kind of an engine's mods.
pub fn engine_kind(engine: Engine) -> DetectKind {
    match engine {
        Engine::Kiln => DetectKind::Kiln,
        Engine::Emf => DetectKind::Emf,
        Engine::ShroudForge => DetectKind::ShroudForge,
        Engine::Eml => DetectKind::Eml,
        Engine::Set => DetectKind::Set,
        Engine::Enshwick => DetectKind::Enshwick,
        Engine::Greeneye => DetectKind::Greeneye,
        Engine::Shroudtopia => DetectKind::Shroudtopia,
        Engine::Flame => DetectKind::Flame,
        Engine::Shroudlink => DetectKind::Shroudlink,
        Engine::Ember => DetectKind::Ember,
        Engine::Dllmod => DetectKind::Dllmod,
        Engine::UltimateAsiLoader => DetectKind::Asi,
        Engine::ReShade => DetectKind::Reshade,
        Engine::OptiScaler | Engine::EmlR => DetectKind::Proxy,
        Engine::ModLoaderProxy | Engine::Aldrich | Engine::LiveMap | Engine::SharedXp | Engine::ChainLoader
            | Engine::NativeFolders => DetectKind::Proxy,
    }
}

fn read_json(path: &Path) -> Option<serde_json::Value> {
    crate::jsonc::parse(&crate::manifest::read_text(path).ok()?).ok()
}

/// A bounded, fail-closed TOML metadata subset. Only top-level strings are read. A top-level array or inline table
/// (`authors = ["You"]`, `exports = ["point:greet"]`) is stepped over with the same string reader, never guessed:
/// its end is the bracket that closes it, so its contents cannot become an identity or side declaration.
fn parse_toml_strings(text: &str) -> Option<serde_json::Map<String, serde_json::Value>> {
    fn string(input: &str) -> Option<(String, &str)> {
        let quote = input.chars().next()?;
        if quote != '\'' && quote != '"' { return None; }
        let delimiter = quote.to_string().repeat(3);
        let multiline = input.starts_with(&delimiter);
        let mut rest = &input[if multiline { 3 } else { 1 }..];
        if multiline { rest = rest.strip_prefix("\r\n").or_else(|| rest.strip_prefix('\n')).unwrap_or(rest); }
        let mut out = String::new();
        loop {
            if multiline && rest.starts_with(&delimiter) {
                rest = &rest[3..];
                for _ in 0..2 {
                    if rest.starts_with(quote) { out.push(quote); rest = &rest[1..]; }
                }
                return Some((out, rest));
            }
            let c = rest.chars().next()?;
            rest = &rest[c.len_utf8()..];
            if !multiline && c == quote { return Some((out, rest)); }
            if c == '\\' && quote == '"' {
                if multiline && rest.starts_with(|c: char| c.is_ascii_whitespace()) {
                    let trimmed = rest.trim_start_matches([' ', '\t']);
                    if !trimmed.starts_with(['\r', '\n']) { return None; }
                    rest = trimmed.trim_start_matches([' ', '\t', '\r', '\n']);
                    continue;
                }
                let escape = rest.chars().next()?;
                rest = &rest[escape.len_utf8()..];
                match escape {
                    'b' => out.push('\u{8}'), 't' => out.push('\t'), 'n' => out.push('\n'),
                    'f' => out.push('\u{c}'), 'r' => out.push('\r'), '"' => out.push('"'), '\\' => out.push('\\'),
                    'u' | 'U' => {
                        let n = if escape == 'u' { 4 } else { 8 };
                        let hex = rest.get(..n)?;
                        if !hex.bytes().all(|b| b.is_ascii_hexdigit()) { return None; }
                        out.push(char::from_u32(u32::from_str_radix(hex, 16).ok()?)?);
                        rest = &rest[n..];
                    }
                    _ => return None,
                }
            } else if c == '\r' && multiline {
                rest = rest.strip_prefix('\n')?;
                out.push('\n');
            } else {
                if c.is_control() && c != '\t' && !(multiline && c == '\n') { return None; }
                out.push(c);
            }
        }
    }
    // The text after an array or inline table that starts `input`. Arrays may span lines and hold comments; inline
    // tables stay on one line (TOML 1.0). `=` belongs only directly inside an inline table, so `key = value` lines
    // inside an array are refused. Bare values are numbers, booleans and dates.
    fn container(input: &str) -> Option<&str> {
        let mut open: Vec<char> = Vec::new();
        let mut rest = input;
        loop {
            let c = rest.chars().next()?;
            match c {
                '[' | '{' => {
                    if open.len() >= 32 { return None; }
                    open.push(c);
                    rest = &rest[1..];
                }
                ']' | '}' => {
                    if open.pop()? != (if c == ']' { '[' } else { '{' }) { return None; }
                    rest = &rest[1..];
                    if open.is_empty() { return Some(rest); }
                }
                '\'' | '"' => rest = string(rest)?.1,
                '#' | '\r' | '\n' => {
                    if open.last() != Some(&'[') { return None; }
                    rest = if c == '#' { rest.split_once('\n').map_or("", |(_, r)| r) } else { &rest[1..] };
                }
                '=' => {
                    if open.last() != Some(&'{') { return None; }
                    rest = &rest[1..];
                }
                ' ' | '\t' | ',' | '.' | '+' | '-' | '_' | ':' => rest = &rest[1..],
                c if c.is_ascii_alphanumeric() => rest = &rest[1..],
                _ => return None,
            }
        }
    }
    if text.len() > 1024 * 1024 || text.chars().any(|c| c.is_control() && !matches!(c, '\t' | '\r' | '\n'))
        || text.replace("\r\n", "").contains('\r') { return None; }
    let mut rest = text.strip_prefix('\u{feff}').unwrap_or(text);
    let mut map = serde_json::Map::new();
    let mut keys = std::collections::HashSet::new();
    loop {
        rest = rest.trim_start_matches([' ', '\t', '\r', '\n']);
        if rest.is_empty() { return Some(map); }
        if rest.starts_with('#') {
            rest = rest.split_once('\n').map_or("", |(_, r)| r);
            continue;
        }
        if rest.starts_with('[') {
            // Metadata is top-level. Tables belong to the engine; do not scan their contents.
            let header = rest.lines().next()?.split('#').next()?.trim();
            let key = header.strip_prefix('[')?.strip_suffix(']')?;
            // an array of tables, `[[setting]]` or `[[point]]`, is a table header too
            let key = key.strip_prefix('[').and_then(|k| k.strip_suffix(']')).unwrap_or(key);
            if key.is_empty() || !key.split('.').map(str::trim).all(|k| !k.is_empty() && k.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')) { return None; }
            return Some(map);
        }
        let (key, after_key) = if rest.starts_with(['\'', '"']) {
            if rest.starts_with("\"\"\"") || rest.starts_with("'''") { return None; }
            string(rest)?
        } else {
            let n = rest.find(|c: char| !c.is_ascii_alphanumeric() && c != '_' && c != '-').unwrap_or(rest.len());
            if n == 0 { return None; }
            (rest[..n].to_string(), &rest[n..])
        };
        if !keys.insert(key.clone()) { return None; }
        rest = after_key.trim_start_matches([' ', '\t']).strip_prefix('=')?.trim_start_matches([' ', '\t']);
        if rest.starts_with(['\'', '"']) {
            let (value, tail) = string(rest)?;
            let max = match key.as_str() { "id" => 64, "version" | "name" => 128, "side" => 16, _ => 1024 * 1024 };
            if value.len() > max || (matches!(key.as_str(), "id" | "version" | "name" | "side") && value.chars().any(char::is_control)) { return None; }
            if key == "version" && !crate::semver::SemVersion::parse(&value).is_ok_and(|v| v.to_string() == value) { return None; }
            map.insert(key, serde_json::Value::String(value));
            rest = tail;
        } else if rest.starts_with(['[', '{']) {
            if matches!(key.as_str(), "id" | "version" | "name" | "side") { return None; }
            rest = container(rest)?;
        } else {
            let end = rest.find(['#', '\r', '\n']).unwrap_or(rest.len());
            let value = rest[..end].trim();
            if matches!(key.as_str(), "id" | "version" | "name" | "side") { return None; }
            let digits = value.strip_prefix(['+', '-']).unwrap_or(value);
            let integer = !digits.is_empty() && digits.bytes().all(|b| b.is_ascii_digit()) && (digits == "0" || !digits.starts_with('0'));
            if value != "true" && value != "false" && !integer { return None; }
            rest = &rest[end..];
        }
        rest = rest.trim_start_matches([' ', '\t']);
        if rest.starts_with('#') { rest = rest.split_once('\n').map_or("", |(_, r)| r); }
        else if let Some(tail) = rest.strip_prefix("\r\n").or_else(|| rest.strip_prefix('\n')) { rest = tail; }
        else if !rest.is_empty() { return None; }
    }
}

pub fn toml_strings(text: &str) -> serde_json::Map<String, serde_json::Value> {
    parse_toml_strings(text).unwrap_or_default()
}

/// Read pack metadata without links, unbounded allocation, or invalid UTF-8 replacement.
pub fn pack_toml(dir: &Path) -> Option<serde_json::Value> {
    use std::io::Read;
    let path = dir.join("pack.toml");
    let meta = std::fs::symlink_metadata(&path).ok()?;
    if !meta.is_file() || meta.len() > 1024 * 1024 { return None; }
    let mut text = String::new();
    std::fs::File::open(path).ok()?.take(1024 * 1024 + 1).read_to_string(&mut text).ok()?;
    Some(serde_json::Value::Object(parse_toml_strings(&text)?))
}

/// A folder in Ember's mods folder, `.../ember/mods/<mod>/` (Ember's mods carry no manifest or known export yet, so the
/// place is what identifies them).
fn in_ember_mods(dir: &Path) -> bool {
    let name = |p: Option<&Path>| p.and_then(|p| p.file_name()).map(|n| n.to_string_lossy().to_ascii_lowercase());
    let parent = dir.parent();
    name(parent).as_deref() == Some("mods") && name(parent.and_then(Path::parent)).as_deref() == Some("ember")
}

/// The one library of an Ember mod folder (Ember: "each mod is one directory holding one library"); None when the
/// folder holds none, several, or another engine's mod DLL.
pub fn ember_library(dir: &Path) -> Option<PathBuf> {
    let dlls = dlls_in(dir);
    let [dll] = dlls.as_slice() else { return None };
    // another engine's mod DLL is that engine's
    let bytes = std::fs::read(dll).ok()?;
    let exports = crate::pe::parse(&bytes).map(|i| i.exports).unwrap_or_default();
    if !crate::pe::is_pe64_dll(&bytes) || detect_dll(dll, &bytes, &exports).is_some() { return None; }
    Some(dll.clone())
}

/// A folder of mods holding EML data mods (`<sub>/mod.json` + `<sub>/src/mod.lua`) next to shroudlink DLLs: shroudlink
/// hands those to kiln-eml, so the Library takes them as EML mods and each DLL on its own.
fn has_eml_subfolder(dir: &Path) -> bool {
    std::fs::read_dir(dir).into_iter().flatten().flatten().map(|e| e.path())
        .any(|p| p.is_dir() && p.join("mod.json").is_file() && p.join("src").join("mod.lua").is_file())
}

fn folder_detected(kind: DetectKind, engine: Engine, dir: &Path, manifest: Option<&serde_json::Value>, what: &str) -> Detected {
    let s = |k: &str| manifest.and_then(|m| m.get(k)).and_then(|v| v.as_str()).map(str::to_string);
    let mut d = detected(kind, Some(engine), dir, String::new());
    if let Some(id) = s("id") {
        d.id = Some(id);
    }
    d.version = s("version");
    if let Some(name) = s("name").or_else(|| s("title")) {
        d.name = Some(name);
    }
    let shown = d.name.clone().unwrap_or_else(|| what.to_string());
    d.reason = mod_reason(engine, &shown);
    d
}

/// DLL files directly in `dir`.
pub(crate) fn dlls_in(dir: &Path) -> Vec<PathBuf> {
    let mut v: Vec<PathBuf> = std::fs::read_dir(dir)
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| e.path())
        .filter(|p| p.is_file() && p.extension().is_some_and(|x| x.eq_ignore_ascii_case("dll")))
        .collect();
    v.sort();
    v
}

/// A folder that holds mods instead of being one: the game's `mods` folder, or a package shaped like the game folder
/// (a `mods` folder next to loader files and readmes). Its mods are the folders and DLLs inside.
pub fn is_container(dir: &Path) -> bool {
    let named = |p: &Path| p.file_name().is_some_and(|n| n.to_string_lossy().eq_ignore_ascii_case("mods"));
    named(dir) || std::fs::read_dir(dir).into_iter().flatten().flatten().any(|e| e.path().is_dir() && named(&e.path()))
}

/// A mod folder made for another engine (None: not one; Kiln's own manifests are checked by the caller first). Order
/// after EMF's archive rules: Flame, ShroudForge package, EML mod, Enshwick pack, SET mod, Shroudtopia, then a folder
/// whose own DLL is another engine's mod (Greeneye, Enshwick, Flame, Shroudtopia).
pub fn detect_folder(dir: &Path) -> Option<Detected> {
    let has = |f: &str| dir.join(f).is_file();
    // a package for Enshrouded ModLoader: a DLL with its .dll.mod manifest directly in the folder
    if let Some(d) = dllmod_folder(dir) {
        return Some(d);
    }
    if has("flame.json") {
        let m = read_json(&dir.join("mod.json"));
        return Some(folder_detected(DetectKind::Flame, Engine::Flame, dir, m.as_ref(), "this Flame mod"));
    }
    // Both engines use capabilities (including runtime). Only SF-specific metadata distinguishes them.
    if has("mod.json") && crate::shroudforge::is_sf_mod(dir) {
        let m = read_json(&dir.join("mod.json"));
        let eml = !crate::shroudforge::is_sf_own_mod(dir) && dir.join("src").join("mod.lua").is_file();
        let (kind, engine, what) = if eml {
            (DetectKind::Eml, Engine::Eml, "this EML mod")
        } else {
            (DetectKind::ShroudForge, Engine::ShroudForge, "this ShroudForge package")
        };
        return Some(folder_detected(kind, engine, dir, m.as_ref(), what));
    }
    if has("pack.toml") {
        // a data pack, or a Luau mod (pack.toml + main.luau): its id, version and name are pack.toml's
        let m = pack_toml(dir);
        let what = if has("main.luau") { "this Enshwick Luau mod" } else { "this Enshwick pack" };
        return Some(folder_detected(DetectKind::Enshwick, Engine::Enshwick, dir, m.as_ref(), what));
    }
    if has("init.lua") && !has("native.json") {
        let m = read_json(&dir.join("mod.json"));
        return Some(folder_detected(DetectKind::Set, Engine::Set, dir, m.as_ref(), "this Shrouded Engine Tweaks mod"));
    }
    // The game folder's shape (a package with loader files and a `mods` folder, or the `mods` folder itself) holds
    // mods; `shroudtopia.json` next to the loader is the loader's own settings, not a mod.
    if is_container(dir) {
        return None;
    }
    if has("shroudtopia.json") {
        return Some(folder_detected(DetectKind::Shroudtopia, Engine::Shroudtopia, dir, None, "this Shroudtopia setup"));
    }
    let dlls = dlls_in(dir);
    let shroudlink_dir = dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case(crate::engine_mods::SHROUDLINK_MODS));
    if shroudlink_dir && !has("mod.json") && dlls.iter().filter(|dll| {
        std::fs::read(dll).ok().and_then(|bytes| crate::pe::parse(&bytes).ok()).is_some_and(|pe| {
            pe.exports.iter().any(|export| SHROUDLINK_MOD_EXPORTS.contains(&export.as_str()))
        })
    }).nth(1).is_some() {
        return None; // an upstream bundle of separate shroudlink modules
    }
    // a folder whose DLL is another engine's mod: the folder is the mod (its other DLLs are the mod's own)
    for dll in dlls {
        let Ok(bytes) = std::fs::read(&dll) else { continue };
        let exports = crate::pe::parse(&bytes).map(|i| i.exports).unwrap_or_default();
        if let Some(d) = detect_dll(&dll, &bytes, &exports)
            && d.kind != DetectKind::Proxy
            && d.kind != DetectKind::Unknown // a modified EML loader: a loader, not a mod that makes its folder one
            && let Some(engine) = d.engine
        {
            if engine == Engine::Shroudlink && has_eml_subfolder(dir) {
                return None; // a folder of mods: each DLL and each EML folder on its own
            }
            let m = read_json(&dir.join("mod.json"));
            let mut found = folder_detected(d.kind, engine, dir, m.as_ref(), &format!("this {} mod", engine.name()));
            // a release zip's shroudlink_mods/ folder holding one mod: the mod is named after its DLL, without the
            // extension, as the same DLL is when it is imported alone or from a bundle of several
            if engine == Engine::Shroudlink && m.is_none()
                && shroudlink_dir
            {
                let stem = dll.file_stem().map(|s| s.to_string_lossy().into_owned());
                found.id = stem.as_deref().map(crate::library::id_from_name).or(d.id);
                found.name = stem.or(d.name);
            }
            return Some(found);
        }
    }
    // (no DLL here is another engine's mod: the loop above returned for those). Ember's importer refuses a folder with
    // more than one library, as kiln-ember does, rather than taking its DLLs as plain mods.
    if in_ember_mods(dir) && !dlls_in(dir).is_empty() {
        return Some(folder_detected(DetectKind::Ember, Engine::Ember, dir, None, "this Ember mod"));
    }
    None
}

/// Extensions of files that are no mods for Kiln but that players drop: saves, Cheat Engine tables, ReShade presets,
/// patched game data, .asi plugins.
pub fn detect_file(path: &Path) -> Option<Detected> {
    let file = path.file_name()?.to_string_lossy().into_owned();
    let low = file.to_lowercase();
    let ext = path.extension().map(|x| x.to_string_lossy().to_lowercase()).unwrap_or_default();
    let d = |kind, engine, reason: String| Some(detected(kind, engine, path, reason));
    if ext == "ksd" || is_save_name(&low) {
        return d(DetectKind::Save, None, format!("{file} is a save file, not a mod. Kiln doesn't import saves here yet; support is coming"));
    }
    if ext == "ct" || ext == "cetrainer" {
        return d(DetectKind::CheatTable, None, format!("{file} is a Cheat Engine table, not a mod; Kiln doesn't load these"));
    }
    if ext == "ini" && low.contains("reshade") {
        return d(DetectKind::Reshade, Some(Engine::ReShade), format!("{file} is a ReShade preset. ReShade runs on its own next to Kiln; Kiln doesn't install it"));
    }
    // OptiScaler's settings and its .asi build (Ultimate ASI Loader can load it): the tool, never a mod
    if low.starts_with("optiscaler") && ext == "ini" {
        return d(DetectKind::Proxy, Some(Engine::OptiScaler), format!("{file} is OptiScaler's settings file. OptiScaler runs on its own next to Kiln; Kiln doesn't install it"));
    }
    if low.starts_with("optiscaler") && ext == "asi" {
        return d(DetectKind::Proxy, Some(Engine::OptiScaler), loader_reason(Engine::OptiScaler, &file));
    }
    if ext == "kfc" {
        return d(DetectKind::Data, None, format!(
            "{file} is a patched game data file: it replaces one of the game's files. Kiln can't apply patched game files yet; support is coming"
        ));
    }
    if ext == "asi" {
        return d(DetectKind::Asi, Some(Engine::UltimateAsiLoader), format!(
            "{file} is an .asi plugin for Ultimate ASI Loader: {}", crate::game_files::ASI_REASON
        ));
    }
    None
}

/// "characters", "characters-3", "3ad85aea", "3ad85aea_info", "3ad85aea-1" (EMF's save-name rule): a save file.
fn is_save_name(low: &str) -> bool {
    let (stem, rest) = if let Some(r) = low.strip_prefix("characters") {
        ("c", r)
    } else if low.len() >= 8 && low.is_char_boundary(8) && low[..8].bytes().all(|b| b.is_ascii_hexdigit()) {
        ("h", &low[8..])
    } else {
        return false;
    };
    let rest = rest.strip_prefix("_info").unwrap_or(rest);
    if rest.is_empty() {
        // 8 hex digits alone are not enough (a hash-named file); "characters" alone is
        return stem == "c" || low.ends_with("_info");
    }
    rest.strip_prefix('-').is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))
}

// ---- loaders: how support for an engine's mods plugs in ----

/// What a loader gets to import one detected item.
pub struct ImportCtx<'a> {
    pub dirs: &'a DataDirs,
    pub detected: &'a Detected,
    /// The real path (a zip's entry is unpacked already).
    pub src: &'a Path,
    pub from: &'a ImportSource,
    pub report: &'a mut ImportReport,
}

/// Support for one Library kind of another engine.
#[derive(Clone, Copy)]
pub struct Loader {
    /// Who provides it ("kiln-shroudforge"), for logs.
    pub name: &'static str,
    /// Imports one detected item into the library (`library::commit_folder` does the content-addressed part), or adds
    /// a `skipped` entry with its reason.
    pub import: fn(&mut ImportCtx) -> Result<()>,
}

fn registry() -> &'static RwLock<HashMap<DetectKind, Loader>> {
    static R: OnceLock<RwLock<HashMap<DetectKind, Loader>>> = OnceLock::new();
    R.get_or_init(|| {
        let mut m = HashMap::new();
        builtin_loaders(&mut m);
        RwLock::new(m)
    })
}

/// Loaders built into kiln-manage. Support for an engine's mods adds one line here:
/// `m.insert(DetectKind::Greeneye, crate::greeneye::LOADER);`
/// Every engine mod kind (EML ... Ember): `engine_mods::import_engine_mod` (content-addressed copy).
fn builtin_loaders(m: &mut HashMap<DetectKind, Loader>) {
    crate::engine_mods::builtin_loaders(m);
    // Ultimate ASI Loader and .asi plugins: a native mod Kiln places in the game folder (game_files)
    m.insert(DetectKind::Asi, Loader { name: "ultimate-asi-loader", import: crate::game_files::import_asi });
}

/// Registers (or replaces) the loader of a Library kind at run time. Returns the previous one.
pub fn register_loader(kind: DetectKind, loader: Loader) -> Option<Loader> {
    registry().write().ok()?.insert(kind, loader)
}

/// The loader of a Library kind, when one is registered.
pub fn loader_for(kind: DetectKind) -> Option<Loader> {
    registry().read().ok()?.get(&kind).copied()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::pe::build_test_dll;

    fn kind_of(exports: &[&str], text: &[u8]) -> ProxyKind {
        crate::pe::classify_bytes(&build_test_dll(exports, text)).kind
    }

    #[test]
    fn every_engine_classifies_by_its_markers() {
        let d8 = "DirectInput8Create";
        assert_eq!(kind_of(&[d8, "emf_loader_identity"], b""), ProxyKind::Emf);
        assert_eq!(kind_of(&[d8], b"..EMF-LOADER-7d3c9f.."), ProxyKind::Emf);
        // ShroudForge's own files as its source builds them: its dbghelp.dll and dinput8.dll (kfc-parser's proxies with
        // mod-loader-bridge) name its config and runtime, its dinput8.dll, winmm.dll and runtimes export their functions
        let sf_dbghelp = b"EML_LOG_FILE_PATH\0shroudforge/config/modloader-config.json\0shroudforge/shroudforge-runtime.dll";
        assert_eq!(kind_of(&["MiniDumpWriteDump"], sf_dbghelp), ProxyKind::ShroudForge);
        assert_eq!(kind_of(&[d8, "ShroudforgeSetDinput8Provider"], b""), ProxyKind::ShroudForge);
        assert_eq!(kind_of(&["timeGetTime", "ShroudforgeStop"], b"shroudforge.log"), ProxyKind::ShroudForge);
        assert_eq!(kind_of(&["shroudforge_create"], b""), ProxyKind::ShroudForge);
        assert_eq!(kind_of(&["KfcRuntimeInitialize"], b""), ProxyKind::ShroudForge);
        // a DLL mod that only names ShroudForge (Loot Rarity Leveler's standalone dinput8.dll) is no ShroudForge file
        assert_eq!(kind_of(&[d8], b"use the ShroudForge package\0ShroudForge settings\0loaded (ShroudForge)"), ProxyKind::Unknown);
        assert_eq!(kind_of(&["MiniDumpWriteDump"], b"EML_LOG_FILE_PATH"), ProxyKind::Eml);
        assert_eq!(kind_of(&["MiniDumpWriteDump"], &utf16("mods\\eml_r\\EML_R.DLL")), ProxyKind::EmlR);
        assert_eq!(kind_of(&["PowerGetActiveScheme"], b"shrouded_engine_tweaks\\plugins"), ProxyKind::Set);
        assert_eq!(kind_of(&["PowerGetActiveScheme"], b"mods\\enshwick\\enshwick.dll"), ProxyKind::Enshwick);
        assert_eq!(kind_of(&["MiniDumpWriteDump"], b"Greeneye Loader 1.2.2"), ProxyKind::Greeneye);
        assert_eq!(kind_of(&["timeGetTime"], b"shroudtopia.dll"), ProxyKind::Shroudtopia);
        assert_eq!(kind_of(&[d8], b"FlameStartRuntime\0flame.json"), ProxyKind::Flame);
        assert_eq!(kind_of(&["SteamAPI_Init"], b"shroudlink server"), ProxyKind::Shroudlink);
        assert_eq!(kind_of(&["SteamAPI_Init"], b"LoadLibraryW steam_api64_o.dll"), ProxyKind::Shroudlink);
        // shroudlink's client addon (the MODS tab) is a mod, its core is not
        let exports = |e: &[&str]| e.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        assert!(is_shroudlink_addon("dinput8.dll", b"shroudlink addon", &exports(&[d8])));
        assert!(is_shroudlink_addon("shroudlink-dinput8.dll", b"shroudlink addon", &exports(&[d8])));
        assert!(!is_shroudlink_addon("dinput8.dll", b"shroudlink core", &exports(&[d8, "CrashHandlerFactory"])));
        assert!(!is_shroudlink_addon("dinput8.dll", b"shroudlink steam_api64_o.dll", &exports(&[d8])));
        assert!(!is_shroudlink_addon("steam_api64.dll", b"shroudlink", &exports(&["SteamAPI_Init"])));
        assert!(!is_shroudlink_addon("dinput8.dll", b"some other mod", &exports(&[d8])));
        let addon = build_test_dll(&[d8], b"shroudlink addon");
        assert!(detect_dll(Path::new("dinput8.dll"), &addon, &exports(&[d8])).is_none(), "left to the Library's DLL rule: a native mod");
        let core = build_test_dll(&[d8, "CrashHandlerFactory"], b"shroudlink core");
        assert_eq!(detect_dll(Path::new("dinput8.dll"), &core, &exports(&[d8, "CrashHandlerFactory"])).unwrap().kind, DetectKind::Proxy);
        assert_eq!(kind_of(&["PowerGetActiveScheme"], b"crates\\ember-loader\\src\\lib.rs"), ProxyKind::Ember);
        assert_eq!(kind_of(&[d8], &utf16("ChainLoader.ini")), ProxyKind::ModLoaderProxy);
        assert_eq!(kind_of(&[d8, "IsUltimateASILoader"], b""), ProxyKind::UltimateAsiLoader);
        assert_eq!(kind_of(&[d8], b"aldrich-modmenu"), ProxyKind::Aldrich);
        assert_eq!(kind_of(&["GetAdaptersInfo"], b"disabled in livemap.ini"), ProxyKind::LiveMap);
        assert_eq!(kind_of(&["PowerGetActiveScheme"], b"disabled in xpshare.ini"), ProxyKind::SharedXp);
        assert_eq!(kind_of(&["CreateDXGIFactory"], b"ReShade 6.3"), ProxyKind::ReShade);
        // OptiScaler names its ini and can load ReShade: it is OptiScaler, ASCII or UTF-16
        assert_eq!(kind_of(&["CreateDXGIFactory"], b"OptiScaler.ini ReShade64.dll"), ProxyKind::OptiScaler);
        assert_eq!(kind_of(&["timeGetTime"], &utf16("OptiScaler.ini")), ProxyKind::OptiScaler);
        assert_eq!(kind_of(&["GetFileVersionInfoW"], b"OptiScaler.log"), ProxyKind::OptiScaler);
        // the name OptiScaler alone (another tool's list of known tools) is not
        assert_eq!(kind_of(&["CreateDXGIFactory"], b"ReShade, OptiScaler"), ProxyKind::ReShade);
        assert_eq!(kind_of(&[d8], b"[Chain] dinput8-chain.ini"), ProxyKind::ChainLoader);
        assert_eq!(kind_of(&[d8], b"nothing known"), ProxyKind::Unknown);
    }

    #[test]
    fn priority_follows_the_table() {
        // ShroudForge's DLLs carry EML's text too: ShroudForge wins
        assert_eq!(kind_of(&[], b"EML_LOG_FILE_PATH shroudforge/config/modloader-config.json"), ProxyKind::ShroudForge);
        // a loader that reads dinput8-chain.ini is still itself
        assert_eq!(kind_of(&[], b"dinput8-chain.ini greeneye"), ProxyKind::Greeneye);
        // UTF-16 texts count, case ignored
        assert_eq!(kind_of(&[], &utf16("SHROUDTOPIA")), ProxyKind::Shroudtopia);
    }

    /// "Put Away Your Weapon" (Nexus 371): EML's dbghelp.dll rebuilt with a native layer of its own (player report
    /// 2026-11-17). Stock EML 0.2.0 names only lib.rs of mod-loader-runtime; the rebuild names native\*.rs too.
    #[test]
    fn a_modified_eml_loader_is_told_from_a_stock_one() {
        let stock = b"EML_LOG_FILE_PATH FieldSet corrupted (this is a bug)crates\\mod-loader-runtime\\src\\lib.rs Attaching runtime loader";
        let modified = b"EML_LOG_FILE_PATH crates\\mod-loader-runtime\\src\\lib.rs event crates\\mod-loader-runtime\\src\\native\\holster.rs:376 \
            m182-holster isEnemy(values)isEnemy(pointers) Errorm182_native.json";
        assert_eq!(eml_loader_extras(stock), None);
        let x = eml_loader_extras(modified).unwrap();
        assert_eq!(x.evidence, "mod-loader-runtime\\src\\native\\holster.rs");
        assert_eq!(x.what(), "a weapon holster hotkey and a PvP patch of the game's faction checks; settings in m182_native.json");
        // own code Kiln does not know (a cross build names it with '/'), and known texts alone, still count
        let unknown = eml_loader_extras(b"EML_LOG_FILE_PATH crates/mod-loader-runtime/src/hotkeys.rs").unwrap();
        assert_eq!((unknown.what(), unknown.evidence.as_str()), ("code Kiln does not recognise".to_string(), "mod-loader-runtime\\src\\hotkeys.rs"));
        assert_eq!(eml_loader_extras(b"EML_LOG_FILE_PATH m182-stancedump").unwrap().what(), "a stance dump key");

        // the classification keeps the kind (an EML loader: kiln-eml stands aside for it when it runs) and says modified
        let class = crate::pe::classify_bytes(&build_test_dll(&["MiniDumpWriteDump"], modified));
        assert_eq!((class.kind, class.modified.as_deref()), (ProxyKind::Eml, Some(x.what().as_str())));
        assert_eq!(crate::pe::classify_bytes(&build_test_dll(&["MiniDumpWriteDump"], stock)).modified, None);
        // ShroudForge's loader carries EML's text and may name runtime files of its own: it is ShroudForge's, not modified EML
        let sf = crate::pe::classify_bytes(&build_test_dll(&[], b"EML_LOG_FILE_PATH shroudforge/config/modloader-config.json mod-loader-runtime\\src\\native\\x.rs"));
        assert_eq!((sf.kind, sf.modified), (ProxyKind::ShroudForge, None));

        // the Library: never "not needed" (Unknown: the import leaves it out with its reason), and its folder is no EML mod
        let exports = vec!["MiniDumpWriteDump".to_string()];
        let d = detect_dll(Path::new("dbghelp.dll"), &build_test_dll(&["MiniDumpWriteDump"], modified), &exports).unwrap();
        assert_eq!((d.kind, d.engine), (DetectKind::Unknown, Some(Engine::Eml)));
        assert!(d.reason.starts_with("dbghelp.dll is a modified EML loader with code of its own (a weapon holster hotkey"), "{}", d.reason);
        assert!(!d.reason.contains("not needed"), "{}", d.reason);
        let plain = detect_dll(Path::new("dbghelp.dll"), &build_test_dll(&["MiniDumpWriteDump"], stock), &exports).unwrap();
        assert_eq!((plain.kind, plain.reason.as_str()), (DetectKind::Proxy, "EML's own loader is in this package: not needed, Kiln runs EML mods"));
        let dir = std::env::temp_dir().join(format!("km-modified-eml-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("dbghelp.dll"), build_test_dll(&["MiniDumpWriteDump"], modified)).unwrap();
        std::fs::write(dir.join("m182_native.json"), b"{}").unwrap();
        assert!(detect_folder(&dir).is_none(), "a folder with a modified loader is not an EML mod of its own");
        assert_eq!(modified_eml_in(&dir), Some(("dbghelp.dll".to_string(), x.what())));
        std::fs::write(dir.join("dbghelp.dll"), build_test_dll(&["MiniDumpWriteDump"], stock)).unwrap();
        assert_eq!(modified_eml_in(&dir), None);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn every_engine_maps_to_its_own_proxy_kind() {
        let mut seen = std::collections::HashSet::new();
        for e in ENGINES {
            assert!(seen.insert(e.engine.proxy_kind()), "{:?} shares a ProxyKind", e.engine);
            assert_eq!(Engine::of_proxy(e.engine.proxy_kind()), Some(e.engine));
            assert!(e.texts.iter().all(|t| t.to_lowercase() == *t), "{:?}: texts are lower case", e.engine);
            assert!(e.proxies.iter().all(|p| is_proxy_name(p)), "{:?}: every proxy is in PROXY_NAMES", e.engine);
        }
        assert_eq!(Engine::of_proxy(ProxyKind::Unknown), None);
        assert_eq!(Engine::of_proxy(ProxyKind::Kiln), Some(Engine::Kiln));
    }

    #[test]
    fn save_names() {
        for yes in ["characters", "characters-3", "3ad85aea_info", "3ad85aea-1", "3ad85aea_info-12"] {
            assert!(is_save_name(yes), "{yes}");
        }
        for no in ["3ad85aea", "character", "3ad85aeg_info", "3ad85aea-", "readme"] {
            assert!(!is_save_name(no), "{no}");
        }
    }

    #[test]
    fn loader_registry() {
        fn noop(_: &mut ImportCtx) -> Result<()> {
            Ok(())
        }
        // every engine mod kind has a built-in loader (engine_mods); files that are no mods have none
        for (kind, name) in [(DetectKind::Shroudtopia, "kiln-shroudtopia"), (DetectKind::Enshwick, "kiln-enshwick"),
                             (DetectKind::Shroudlink, "kiln-shroudlink"), (DetectKind::Ember, "kiln-ember")] {
            assert_eq!(loader_for(kind).map(|l| l.name), Some(name));
        }
        // .asi packages: a native mod placed in the game folder (game_files)
        assert_eq!(loader_for(DetectKind::Asi).map(|l| l.name), Some("ultimate-asi-loader"));
        assert!(loader_for(DetectKind::Data).is_none());
        assert!(register_loader(DetectKind::Data, Loader { name: "test", import: noop }).is_none());
        assert_eq!(loader_for(DetectKind::Data).map(|l| l.name), Some("test"));
        registry().write().unwrap().remove(&DetectKind::Data);
    }

    #[test]
    fn toml_strings_reads_the_top_level_only() {
        let m = toml_strings("\u{feff}# a pack\nid = \"you.lanterns\" # the id\nversion = '1.0.0'\nname = \"L\\u00e4nterns \\\"x\\\"\"\n\
            description = \"\"\"\nid = \"not.this\"\n\"\"\"\nn = 3\nside = \"server\"\n\
            [requires]\nversion = \"9.9.9\"\n");
        assert_eq!(m.get("id").and_then(|v| v.as_str()), Some("you.lanterns"));
        assert_eq!(m.get("version").and_then(|v| v.as_str()), Some("1.0.0"));
        assert_eq!(m.get("name").and_then(|v| v.as_str()), Some("L\u{e4}nterns \"x\""));
        assert_eq!(m.get("side").and_then(|v| v.as_str()), Some("server"));
        assert!(m.get("n").is_none() && m.get("description").is_some());
        assert!(toml_strings("{}").is_empty() && toml_strings("id = \"open").is_empty());
    }
}
