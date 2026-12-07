//! Dedicated servers the launcher manages: local instances (kilnctl's instance files,
//! `~/.config/kiln/instances/<name>.toml`, Windows `%APPDATA%\Kiln\instances\`) and remote ones reached over SSH.
//! Servers keep today's layout: library mods are synced into `<server>/kiln/mods/<id>/` with a
//! `.kiln-source.json` marker, and switched off with `.disabled`, so other tools and the gate keep working. Managed packages instead occupy one `<id>.kiln`
//! file in that mods root; ownership is recorded outside it and off copies live in `kiln/disabled/kiln/`.

/// Drag and drop onto a server's Mods page: import, a plan of what goes where, then the install.
pub mod add;
/// (0.2.0-dev.32.14) Which running process is a server's run after a launcher restart: the run record, adoption.
pub mod adopt;
pub mod backup;
/// The Console view's source: the capture file of a windowless start, levels, following.
pub mod console;
pub mod control;
/// (0.2.0-dev.32.26) What a mod does to players' characters that a change of a server's mods says first (skill costs,
/// characters changed at join).
pub mod effects;
/// enshrouded_server.json, the game log, the savegame folder (kilnctl's server.rs).
pub mod game;
pub mod instance;
/// (0.2.0-dev.32.26) The server Mods page's own changes: removals into the launcher's backups with an Undo, copies put
/// there by hand replaced on the player's yes, and the plan that makes a server's mods match a profile.
pub mod manage;
/// /proc lookups of server processes, UDP ports, signals (kilnctl's procs.rs).
pub mod procs;
/// Steam installs started without Steam: the Proton build, prefix and launch options Steam would use.
pub mod proton;
pub mod query;
pub mod remote;
/// Rented servers' records (the transfers: crate::rented, feature `rented`).
pub mod rented;
pub mod run;
pub mod settings;
pub mod steamcmd;
/// (0.2.0-dev.31.31) What brings a server back: restarts on Kiln.Admin's marker, crash restarts, the update first.
pub mod supervise;

#[cfg(all(test, unix))]
mod tests;
#[cfg(all(test, windows))]
mod tests_windows;

use crate::manifest::Clients;
use crate::state::BootJson;
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ServerState {
    Stopped,
    Starting,
    Running,
    Stopping,
    Unknown,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerStatus {
    pub id: String,
    pub state: ServerState,
    pub pid: Option<u32>,
    pub uptime_s: Option<u64>,
    /// Whole seconds from process spawn until readiness on the last successful local start.
    pub last_start_s: Option<u64>,
    pub players: Option<u32>,
    pub kiln: Option<String>,
    /// Kiln in the server folder, running or not: the runtime version of its install receipt (`kiln/.install.json`),
    /// else the version of a Kiln `dinput8.dll` put there without the installer (`"unknown"` when it names none).
    /// None when the folder has no Kiln, and for a remote server (not known).
    #[serde(default)]
    pub installed: Option<String>,
    pub boot: Option<BootJson>,
    /// Current local run's capability snapshot; unknown for remote/rented servers (since 0.2.0-dev.32.15).
    #[serde(default)]
    pub capabilities: Option<crate::state::CapabilitiesJson>,
    /// Current local executable's record check, including while stopped (since 0.2.0-dev.32.15).
    #[serde(default)]
    pub build: Option<crate::direct::BuildCheck>,
    pub endpoint: Option<crate::admin::protocol::Endpoint>,
    /// (0.2.0-dev.32.14) A server process runs from this folder that this launcher cannot plainly call its own run (no
    /// record names it, the recorded run ended and another runs, or this user may not end or look into it): what the
    /// Servers page says, with Stop and Keep running (adopt.rs). Absent otherwise.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub still_running: Option<adopt::StillRunning>,
    /// (since 0.2.0-dev.32.15) the build packs of the server's exe (docs/kiln/build-packs.md): the installed pack that
    /// stands in for Kiln's data of it and what the last index read removed (`buildpacks::note`); None for none, and for
    /// a remote server.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub pack: Option<crate::buildpacks::PackNote>,
    /// (since 0.2.0-dev.32.17) Kiln is in the folder of this running local server, yet this run never loaded it
    /// (run::kiln_silent_of): the server page's warning with its repair, and the report's `server-kiln-silent`. Absent
    /// otherwise.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kiln_silent: Option<KilnSilent>,
}

/// (since 0.2.0-dev.32.17) A running managed local server whose run expected Kiln but never loaded it: Kiln's
/// dinput8.dll writes `kiln/logs/proxy.log` first thing in every start, and this run has none (and no boot.json or
/// Kiln.Admin endpoint either) once its world runs or [`run::KILN_SILENT_AFTER_S`] passed.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KilnSilent {
    pub pid: u32,
    /// The Kiln in the folder (ServerStatus.installed).
    pub installed: String,
    /// When the process started (RFC 3339 UTC), when it can be read.
    pub started: Option<String>,
    /// proxy.log's last write (RFC 3339 UTC): a start before this run's; None: there is none.
    pub proxy_log: Option<String>,
    /// Windows: whether the server process has Windows' "prefer system images" rule (which loads System32's
    /// dinput8.dll instead of Kiln's); None: not Windows, or not readable.
    pub server_prefers_system32: Option<bool>,
    /// Windows: whether this launcher has that rule (what the servers it starts with std's start inherit,
    /// run::spawn_windowless); None: not Windows.
    pub launcher_prefers_system32: Option<bool>,
}

/// `<server>/kiln/mods/<id>/.kiln-source.json`: where a synced mod came from.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SourceMarker {
    pub format: u32,
    pub library: crate::library::LibraryRef,
    pub synced: String,
    pub by: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerMod {
    pub id: String,
    pub version: Option<String>,
    /// Folder or package file name.
    pub folder: String,
    /// On at next start (a package outside the disabled root; a folder without `.disabled`).
    pub enabled: bool,
    /// A same-id managed folder takes precedence over this package.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub folder_conflict: bool,
    /// From the sync receipt; None for a mod put there by hand.
    pub source: Option<crate::library::LibraryRef>,
    pub clients: Option<Clients>,
    /// From state/mods.json while the server runs.
    pub state: Option<crate::state::ManagedState>,
    /// kiln (kiln/mods) or native (kiln/native); None reads as kiln.
    #[serde(default)]
    pub kind: Option<crate::manifest::ModKind>,
    /// A Kiln mod whose kiln.mod.json says `"steamMessages": true` (since 0.2.0-dev.30.3): it talks to other players
    /// over Steam peer messages. Written only when true, so older launchers read the list as before.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub steam_messages: bool,
    /// (since 0.2.0-dev.32.26) The mod's display name from its manifest (Kiln, native, `.kiln`, an engine mod's
    /// mod.json); absent when it has none.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    /// (since 0.2.0-dev.32.26) Where it loads, from its manifest (an engine mod: its mod.json or its kind's default);
    /// absent when the manifest can't be read.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub side: Option<crate::manifest::Side>,
    /// (since 0.2.0-dev.32.26) It changes skill costs, or changes characters when players join (effects.rs): removing or
    /// switching it off (skill costs), adding or switching it on (characters) asks first. Absent when neither.
    #[serde(default, skip_serializing_if = "effects::ModEffects::is_empty")]
    pub effects: effects::ModEffects,
    /// (since 0.2.0-dev.32.26) Where it is, relative to the server folder (`kiln/mods/night-owl`,
    /// `kiln/disabled/kiln/night-owl.kiln`): the Mods page's Show in files and Copy path.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub path: Option<String>,
}

/// Kiln.Network's `kiln/config/network.json` keys the modpack flow adds (existing keys
/// stay as NetworkConfig.cs reads them).
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct NetworkModpackConfig {
    /// Overrides the generated `kiln/data/kiln-network/server-id`.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub server_id: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub server_name: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub modpack: Option<crate::profile::ModpackRef>,
    /// Send server id/name, modpack and required[] in REJECT/WELCOME (default true).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub advertise: Option<bool>,
}
