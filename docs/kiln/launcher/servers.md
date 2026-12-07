# Servers in the Kiln Launcher

Dedicated servers the launcher lists, installs, runs and administers. Code: `crates/kiln-manage/src/server/**`,
`src/admin/**`, `src/modpack.rs`; Tauri commands `launcher/src-tauri/src/commands/{server,admin,modpack}.rs`; pages
`launcher/src/pages/servers/**`. Contracts: [contracts.md](contracts.md) sections 4, 7, 9;
admin transport: [admin-protocol.md](admin-protocol.md).

## Build & features (since 0.2.0-dev.32.15)

A dedicated server's overview shows one **Build & features** panel: verification status, how many capabilities are off,
and an expandable list of readable feature names and Kiln's reasons. While the server runs it sits at the top of the
overview; while it starts, at the top of the start's column, above the stages. Both read one selection of the current
run's report, and an expanded list scrolls with the page, so the numbers and the console stay within reach. In
0.2.0-dev.32.15 and 32.16, a server with the web panel mod (Kilnwarden) gained another copy of the panel each time the overview
updated, each older copy frozen at its old counts: the panel and **Open web panel** had the same React key. Since
0.2.0-dev.32.17 the panel has no key and the page shows one. Real gaps come first, then the separate waiting-for-session
count. Wrong-side rows and known missing client-only services sit under a collapsed **Client features (normal on a
dedicated server)** group. They do not count as off or turn **Verified** into **Verified with holds**. Missing server
services, unknown reasons and real symbol gaps still count as off, even when their names start with `ui.`. This is
read-only information, not a switch or permission to run an unverified build.

For local servers, `server_status.build` checks the executable now against the installed build records, even when
stopped. `server_status.capabilities` reads `kiln/state/capabilities.json` only when `boot.json` belongs to the running
server and the two reports agree on process, executable, side, core version and run (since 0.2.0-dev.32.17 the boot id
both files carry; with an older Kiln, the write time). A missing file or a stale
report means an unknown count, never zero off. After an update an old boot cannot certify the new executable. A local
start/restart also discards the cached previous run: until a new boot and its paired snapshot arrive, the panel says
Kiln has not reported this run's features. Windows checks the server PID; Linux does not compare a Linux PID with a
Wine PID (the backend checks process start and file time). Since 0.2.0-dev.32.17 `boot.json` has `bootStarted`, the
boot's start to the millisecond, so a run that starts within the same second as the launcher's Start or Restart is
shown. An older Kiln writes `started` and `written` to the second only: a run of it that starts within that second, and
whose `bootMs` cannot prove it started after it, stays unknown for that run rather than risk showing the previous one.
Remote SSH and rented hosts do not currently supply this snapshot or executable check, so their overview leaves the
panel out (it could only say "unknown") and never reuses a local server's report. See [capabilities](../services/caps.md#launcher-display-since-020-dev3215)
for the count's meaning and the source schemas.

## Kinds of server (`ServerInstance.runner`)
| Runner | What | Start | Stop |
|---|---|---|---|
| `kilnctl` (Linux) | a kilnctl instance file (`~/.config/kiln/instances/<id>.toml`), Wine (pinned GE-Proton) with its own prefix `<dir>.pfx`, a SteamCMD install | Wine in its own session (`setsid`), output appended to kilnctl's run log (the capture file) | `systemctl --user stop kiln@<id>` when that unit runs, else SIGINT, the save, `wineserver -w` (SIGKILL + `wineserver -k` after the stop timeout) |
| `steam` | a server the Steam client installed (found in the Steam libraries, `source: "steam"` until imported) | Linux: without Steam, the Proton build's own wine in Steam's Proton prefix (below); Windows: like `windows` | SIGINT (Windows: like `windows`); **refused while players are online** (A2S, else the admin `players` op) |
| `windows` | the exe, on Windows | the exe with `CREATE_NO_WINDOW`, output into the capture file | Ctrl-C into the server's console (AttachConsole + GenerateConsoleCtrlEvent; the game saves and exits), else the admin `save_now` op, then TerminateProcess |
| `remote` | another machine over SSH (`remote {host, port?, dir, instance?}`) | `ssh <host> kilnctl start <instance>` | `ssh <host> kilnctl stop <instance>` |
| `rented` (0.2.0-dev.31.33) | a server at a game host, reached only through its file access: SFTP, FTPS or FTP ([Rented servers](#rented-servers)) | refused: the host's panel | refused: the host's panel |

A start returns when the game log says `LoadEcsScene to Run` (or fails: the process vanished, 10 min timeout). kilnctl
and the launcher manage the same kilnctl instances; `kilnctl status <id>` and the launcher agree.

## Start stages

`kiln://task` carries an optional `stage` alongside `progress` and `message`. A local start reports these stages in order.

| Stage | What happens |
|---|---|
| `preparing` | Check the instance and prepare its active profile when required. |
| `wine` | Resolve the Wine or Proton runner and prepare its prefix as needed. Only where a Wine runs the server (kilnctl, a Steam install on Linux): a Windows server and a Steam install on Windows skip it. |
| `process` | The runner has spawned (the start message includes its PID) and the process has written no log yet. |
| `world` | The process writes its log (the game's, or Kiln's from inside it): wait for the readiness line while reporting game-log progress. |
| `running` | The server has reported that its world is ready. |

A restart starts with `stopping` and then follows the start stages. An SSH start reports `preparing` before the
command and `running` when remote `kilnctl start` succeeds.

A start ends on either readiness sign: the game log's `LoadEcsScene to Run`, or Kiln's own
`tick: server world 0x… started` in `kiln/logs/kiln.log`, which can reach disk well before the game flushes its log.
`ServerStatus.state` reads both too (kiln.log only when written since the server process started: Kiln renames the
last run's log when it starts), so a start that ended on Kiln's line does not read as starting again afterwards.

The new-server wizard's Try again sends `server_create` again with `resume: true`: a create that failed half way
left the server listed (its instance file is written first), and a resumed create finishes that server in the same
folder (it keeps the instance file and runs the copy, SteamCMD, the config and the prefix again). It is refused for a
server in another folder, one that runs, and anything a create does not make (a Steam library install, a remote
server).

`ServerStatus.lastStartS` is the last successful local start's elapsed time from spawn to readiness in whole seconds.
The launcher writes it atomically to `<state>/<id>.run.start.json` beside the capture log, using the same instance
name as the log. Failed and canceled starts preserve the previous value. The field is available while the server is
stopped and can seed a time estimate during the next world load. It is `null` before a measurement is available and
for remote servers.

**No window, ever**: the server's output shows only in the launcher. Every
local start sends the server's stdout and stderr into its capture file and gives it no terminal, so Wine gives it a
console without a window; the server runs in its own session and outlives the launcher. No Wine process the launcher
or kilnctl starts (the server, `wineboot`, `reg`) can reach a display: `DISPLAY` is unset and `WAYLAND_DISPLAY` names
a socket that does not exist (`kiln-no-display`). Unset is not enough: libwayland then connects to
`$XDG_RUNTIME_DIR/wayland-0`, the desktop's compositor (measured: two connections from a server start in a prefix
without `Graphics=null`), so a console, message box or crash dialog would open on the desktop. The server runs fine
without any display (measured, GE-Proton 11-11).

**Steam installs** (`server::proton`, Linux). Steam's Play button (and `steam://`) runs the server through Proton's
`steam.exe`, which gives every console program a console window (a Steam-started server shows one, titled
`S:\steamapps\common\EnshroudedServer\enshrouded_server.exe`). The launcher starts it itself, with what Steam would
use, read-only from Steam's files (never writes Steam's configuration or the prefix's registry):
- the Proton build: the app's mapping in `config/config.vdf` (`CompatToolMapping/2278520`), else the default mapping
  (app 0), else the build named in the prefix's `config_info`; looked up in `compatibilitytools.d` (folder or
  registered name) and Valve's `steamapps/common/Proton*`;
- the prefix `<library>/steamapps/compatdata/2278520/pfx` (missing: "start it once from Steam"); refused when Proton
  would upgrade it first (`<compatdata>/version` differs from the build's `CURRENT_PREFIX_VERSION`);
- the launch options (`userdata/*/config/localconfig.vdf`): `VAR=value` words before `%command%` are the environment
  (`WINEDLLOVERRIDES` is added to Kiln's `mshtml=;dinput8=n,b`; `WINEPREFIX`, `DISPLAY`, `LD_PRELOAD` are left out),
  words after it are arguments, wrappers (`gamemoderun`) are left out; all noted in the console.
The server then runs under `<build>/files/bin/wine` like a kilnctl instance; without `steam.exe` it loads the
`steamclient64.dll` next to it, like a SteamCMD install. Valve's own Proton builds are made for Steam's runtime
container; their wine is run directly too (works for GE-Proton; untested for Valve's).

**Where servers come from** (`instance::list`): kilnctl instance files, then launcher records `<data>/servers/<id>.json`
(steam/windows/remote servers, renamed entries), then Steam installs nobody recorded (ids `steam`, `steam-2`, ...).

**New server** (`server_create`, Linux): writes the kilnctl instance file (the same text as `kilnctl init`, wine pinned
to the newest GE-Proton), copies the game files with `cp -a --reflink=always` from `reflinkFrom` when given (free on
btrfs/XFS; config, saves, logs, Kiln and dinput8.dll are not copied), runs `steamcmd +app_update 2278520 validate`
(progress from its `progress:` lines), writes `enshrouded_server.json` (name, port), creates the prefix (`wineboot -i`,
`Graphics=null`). Kiln goes in afterwards with `server_deploy` (a runtime bundle through `kiln_manage::install`).
**Import** (`server_import`): a Steam library folder becomes a steam record; any other folder a kilnctl instance.
**Remove** forgets the server; `deleteFiles` also deletes its folder, prefix and backups (never a Steam install, never
while it runs).

## Supervision: restarts, crash restarts, the update before a restart (0.2.0-dev.31.31)

Asked for by Genshi (Nexus Mods, Kiln 301): scheduled backups with a number to keep, daily restarts, crash recovery, an
own SteamCMD location and a game update on restart. The schedules themselves (backups every N hours or at times with
keep-K, daily restarts with in-game warnings) are Kilnwarden's (the web panel mod: its Schedules and Supervision pages);
Kiln provides what brings a server back and the settings Kilnwarden reads and writes. Code:
`crates/kiln-manage/src/server/supervise.rs` (the decisions and the driver), `launcher/src-tauri/src/supervise.rs` (the
launcher), `runner/kilnctl/src/supervise.rs` (`kilnctl supervise`), Kiln.Admin's `Ops.Supervisor.cs` and `Ops.Restart.cs`.

**What a supervisor does.** It starts the server with `KILN_RUN_ID` (this run) and `KILN_RESTART=<its name>` in its
environment, then looks every few seconds:
- **A restart someone asked for** (Kiln.Admin's `server_restart`: a Kilnwarden restart schedule, its Restart button):
  the server counts down in chat, saves, writes `kiln/data/kiln-admin/restart.json` with this run's id and exits 0; the
  supervisor starts it again.
- **A crash**: the process is gone with none of the signs of a stop (no stop asked for through the supervisor, no marker
  of this run, no `Trigger gameflow shutdown` in the game log and no `lifecycle: the game began its shutdown` in kiln.log
  since the run started). The supervisor starts it again and links the newest `kiln/crash-reports/` file written during
  the run. A server that dies before its world ran, on a start the supervisor did not make, is a failed start (that
  start's own error), not a crash.
- **Never after a deliberate stop.** The launcher's Stop, Restart, Update the game, Install Kiln and Remove, and Ctrl-C in
  `kilnctl supervise`, say so before they stop the server; a stop from anywhere else that lets the game save (kilnctl,
  Steam, a console's Ctrl-C) logs the game's shutdown line. Either wins over a marker and a crash, and calls off a
  restart that waits for its backoff.
- **Backoff and limit**, for every restart the supervisor makes (requested or after a crash), so nothing loops: it waits
  10 s, then 30 s, then 60 s (the last wait repeats); after 3 restarts in 10 minutes it gives up and says why
  ("restarted 3 times in 10 minutes: not again until it is started by hand"). A start by hand ends the give-up.
- **The update before a restart**: when the marker says `"update": true` (`server_restart {update: true}`, Kilnwarden's
  "Update the game first") or `supervisor.json` says `updateOnRestart`, SteamCMD updates the game first (`app_update
  2278520` without `validate`: only what changed). A Steam install is left to Steam. A failed update is logged and the
  build there starts.

**The files** (Kiln.Admin's data folder `kiln/data/kiln-admin/`):
- `supervisor.json` (format 1): `crashRestart {enabled (default true), limit (1-10, default 3), windowMinutes (1-1440,
  default 10), backoffSeconds (1-8 waits of 0-3600 s, default [10, 30, 60])}`, `updateOnRestart` (default false).
  Kiln.Admin's `supervisor_set` writes it (Kilnwarden's Supervision page); a hand edit works too. A file that can't be
  used (not JSON, out of range) counts as the defaults, and the state file says why. It never names a program or a path.
- `supervisor-state.json` (format 1), written by the supervisor: `via` ("launcher", "supervise", "kilnctl"), `runId`,
  `pid`, `heartbeat` (rewritten at least every 20 s while it watches), `phase` ("running", "waiting", "restarting",
  "stopped", "gaveUp"), `nextRestart`, `gaveUp`, `restartsInWindow`, the settings in use, `steamcmd` (the program it
  runs), `lastExit {at, kind: stopped|restart|crash|failedStart|elsewhere, why, report?}`, `lastRestart`, `lastUpdate`
  and its last 30 log lines. Kiln.Admin returns it with `supervisor_get`, and counts a restart as supported for a
  launcher or supervise run only while this file names the run and its heartbeat is younger than 60 s
  ([admin-protocol.md](admin-protocol.md) section 11).

**SteamCMD location.** Settings > Game & Kiln > SteamCMD (`settings.json` `steamcmdPath`): the
program, or the folder that holds it (steamcmd.exe on Windows, steamcmd.sh or steamcmd elsewhere; the Windows SteamCMD is
refused on Linux, where it would run under Wine). It is checked when it is saved and never run then; empty: `steamcmd` on
PATH, as before. It is used for New server, Update the game and the update before a restart. kilnctl has its own:
the instance key `steamcmd = "<path>"`, and `kilnctl supervise --steamcmd <path>`. Only these set it: nothing a server
or a web panel says changes which program the launcher or kilnctl runs (Kilnwarden shows it read-only).

**What runs where.**

| Where the server runs | Requested restarts (and the update first) | Crash restarts | While |
|---|---|---|---|
| Started by the Kiln Launcher (Windows or Linux) | the launcher | the launcher, with supervisor.json's backoff and limit | **only while the launcher runs**: closing its window quits it unless **Keep running in the tray when closed** is on (0.2.0-dev.32.9); a quit launcher leaves the servers running, unsupervised (Kiln.Admin then says "restart: unknown"). A launcher started again takes over the servers its earlier run started that still run (by their run record, below) |
| kilnctl's systemd unit (Linux, 24/7) | `kilnctl run` exits 75, the unit starts it again; `kilnctl run` runs SteamCMD first when asked | systemd: `Restart=on-failure`, 15 s, at most 5 starts in 10 minutes (the unit's numbers; supervisor.json's are not used) | always (the unit) |
| A plain Windows dedicated server | `kilnctl supervise <server folder>` | `kilnctl supervise`, with supervisor.json's backoff and limit | while `kilnctl supervise` runs (below) |
| A rented host or a container | the host decides; with `KILN_RESTART=host` (a container with `restart: unless-stopped`) Kiln.Admin says "supported" | the host's own | the host |

The launcher supervises the local servers it starts (kilnctl instances, Steam installs, Windows servers), never a
remote one (that machine's kilnctl does), and never a kilnctl instance whose `kiln@` unit is active (systemd does).

**After a launcher restart (0.2.0-dev.32.14).** A start records the server's process once it is there
(`kiln_manage::server::adopt`): `<id>.run.proc.json` beside the capture file (`~/.local/state/kiln/` on Linux,
`%LOCALAPPDATA%\Kiln\state\` on Windows) with the pid, the program's path, the process start (`linux:<boot id>:<start
ticks>` from /proc, `windows:<creation time>` from GetProcessTimes), the run id and who supervises it. A launcher started
again (after its self-update, a crash or a quit) takes a running server back only while all three still match, so a pid
the system gave to another process is never taken; console, status, Stop and the supervision then work as before the
restart. Before a self-update's restart or installer, and on exit, the launcher checks its supervised servers' records
(`Supervised::leaving`: a missing record is recreated only with positive process run provenance). A server started by
0.2.0-dev.32.13 or earlier has no record: on Linux its `supervisor-state.json` counts only when it names the pid, its
heartbeat is no older than the process, and the process's initial `KILN_RUN_ID` and `KILN_RESTART` match. Windows cannot
prove legacy ownership through its limited-query process API, so these older runs show the notice instead. A corrupt
or mismatching record never falls back to the legacy heuristic. A stop that ended the run, and Remove, drop the record.
Concurrent writers use separate exclusively created temporary files and atomic replacement, never a shared temp file.

When a server process runs from the folder that the launcher cannot plainly call its own run, `ServerStatus.stillRunning`
says why: `noRecord` (no record names it: started from Steam, by hand or by an older launcher), `otherProcess` (the
recorded run ended and another process runs), `rights` (Windows: it runs with rights this launcher does not have, i.e. it
was started while the launcher ran as administrator) or `hidden` (Windows does not let this launcher read its program).
The server's pages then show a notice with **Stop** (the normal stop) and **Keep running** (`server_keep_running`: that
process is the server's run from then on, without supervision; refused when another process runs by then). A Start is
refused with the same words while any server process runs from the folder: nothing is blocked silently. A process whose
program the launcher may not read no longer reads as "not running" on Windows. When the system refuses a stop (Ctrl-C
and the end need rights the launcher lacks), the launcher asks Kiln.Admin to save and stop the server from inside
(`server_restart` with no countdown, by "Kiln Launcher (Stop)"); this requires the native process identity and its
loopback TCP listener's OS-reported owner to match. A shared file bridge is never used for this destructive fallback.
Without a verifiable Kiln.Admin endpoint the error says how to stop it (start the launcher as administrator once, or
end enshrouded_server.exe in Task Manager). Every local stop holds the original process (a Linux pidfd or Windows
process handle) and rechecks its exact identity before signalling, force-ending, or asking Kiln.Admin to save/stop.
An unreadable identity is never signalled on the strength of a recorded pid alone. A server that kilnctl's systemd unit
runs gets no notice.

(0.2.0-dev.32.17) When Kiln is in the folder of a running launcher-managed local server but this run never loaded it,
`ServerStatus.kilnSilent` says so (`run::kiln_silent_of`): Kiln's `dinput8.dll` writes `kiln/logs/proxy.log` first thing in
every start, and this run left none (nor a `boot.json` or Kiln.Admin endpoint) once a fresh log says its world runs or
45 s passed. The run record must say this start expected Kiln: `KILN_DISABLE=1` starts are not warned about. Older
records and starts outside the manager have unknown intent and do not trigger the warning. It
names the pid, the installed Kiln, the process start, the last `proxy.log`'s time and, on Windows, whether the server
process and the launcher have Windows' "prefer system images" rule. The server's pages then show "Kiln did not load on
this server" with **Repair** (stop, `server_deploy` of the installed version's bundle, else the newest for servers, and
start again), and a support report gets the finding `server-kiln-silent`. The Servers list's ··· menu offers **Reinstall
Kiln** for a server on the newest Kiln (the same version again), where its **Update Kiln** used to stay greyed out.

Windows' "prefer system images" rule (the image-load mitigation PreferSystem32Images) makes the loader take a DLL from
System32 before the exe's folder, and every process passes it on to the processes it starts; a creation attribute cannot
turn it off for a child. A launcher that inherited it (from its installer, started by a program that had it) would start
every server with Windows' own `dinput8.dll`: the server runs vanilla and writes no `proxy.log`. This mechanism was
reproduced on win1 with a stand-in server. A player reopening the launcher before his successful start is consistent
with it, but his failed process's policy was not recorded. Such a launcher (launcher.log says so
once at its start: `windows: this launcher has Windows' "prefer system images" rule ...`) starts a Windows server as a
child of the desktop's shell, Explorer, which has no such rule (`run::spawn_windowless`, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS:
the server's rule, token and job come from Explorer; only its stdin and output handles are passed). The shell must
have the same user, session and integrity as the launcher; otherwise no handles are copied into it and the usual
start is used, with a warning. An elevated launcher is never silently downgraded to a non-elevated Explorer. Without a usable
shell the start goes as before and its task says Kiln may not load and to open the launcher again from the Start menu.

**A plain Windows server: `kilnctl supervise`.** `kilnctl.exe` is in the runtime package:

    kilnctl supervise "D:\EnshroudedServer" [--steamcmd "C:\steamcmd\steamcmd.exe"]

It starts the server without a window (its output in `%LOCALAPPDATA%\Kiln\state\<id>.run.log`, the id from the folder's
name), stays in its console and restarts the server as above; Ctrl-C stops the server with its save and ends.
Closing the window ends only the supervisor (the server keeps running unsupervised). To have it start with Windows,
add a Task Scheduler entry by hand (Kiln installs none):
- Task Scheduler > Create Task. General: "Run only when user is logged on" (it needs a console), name it.
- Triggers: At log on (or At startup, with "Run whether user is logged on or not": then it runs without a visible
  console and is stopped from Task Scheduler, which ends the server without its save: prefer At log on).
- Actions: Start a program, `C:\path\to\kilnctl.exe`, arguments `supervise "D:\EnshroudedServer"` (and
  `--steamcmd ...`).
- Settings: untick "Stop the task if it runs longer than 3 days".

## Console
`kiln_manage::server::console`, component `ServerConsole.tsx` (on the server's Overview).
- **Capture file** `<state>/<id>.run.log` (`$XDG_STATE_HOME/kiln`; Windows `%LOCALAPPDATA%\Kiln\state`): the file
  `kilnctl start` already writes. Each start appends a marker (`---- kiln-launcher start <id> at <time>`, kilnctl's
  `---- kilnctl start ...`) and `kiln-launcher: ...` notes (what ran, Proton build, launch options); a start rotates a
  file over 8 MiB to `.old`. The console shows the last run (up to 5000 lines, `truncated` when cut).
- **Reattach**: the server writes into the file, not into the launcher; a reopened launcher reads it again.
- **Levels**: the game prints every line of `logs/enshrouded_server.log` to stdout without its `[I|W|E time]` prefix
  (stdout = the game log + Wine/Steam lines, in lockstep, not buffered); a captured line takes the level of the same
  text in the game log. Wine's `err:`/`warn:`/`fixme:` lines and `wine: ...` are known by prefix; the launcher's and
  kilnctl's lines are `meta`.
- **Source**: `capture` while the capture is no more than a minute older than the game log; else `gamelog` (the
  server was started by Steam, systemd or by hand: its game log, levels from the prefixes); `none` before any output.
  A follower re-checks every 2 s and sends a `reset` when the source changes.
- **Commands**: the command line (`kiln>`) runs Kiln commands over the server's shared admin session (`admin_call` op
  `command_run`) while Kiln.Admin is connected, with Tab completion (`command_complete`), history, "run as" a player
  and the command list (`commands_describe`); mounted only while the server runs.
- Tauri (contract additions): `server_console_open(serverId, maxLines: number | null)` ->
  `{subscription, serverId, source, path, lines: {text, level}[], truncated}`; `server_console_close(subscription)`;
  event `kiln://console {subscription, serverId, reset, source, path, truncated, lines}` (lines in batches of up to
  2000, every 0.5 s; `reset`: the lines replace the view). At most 16 open consoles (the oldest is closed). Remote
  servers: `unsupported`.

## Pages (`/servers/:id/...`)
One grouped list per server replaces the server tabs and the admin tabs (`launcher/src/shell/serverNav.ts`): Run
(Overview, Logs, Tick stats), World (Players, Map, Zones, Spawn, Creatures, Combat, World), Data (Items, Game data,
Content, Permissions), Files (Settings, Configs, Mods, Backups, Saves, Modpack, Crashes). The layout
(`ServerLayout.tsx`) shows the server's name (a button: change server), its live sentence (state, uptime, players, the
admin connection) and Start or Restart and Stop; Update the game, Install Kiln (Update Kiln once the folder has Kiln:
`ServerStatus.installed` or a running Kiln), the admin transport and Remove sit in its `···` menu (Install Kiln only for
local servers). It holds the shared admin session while the server runs. (0.2.0-dev.32.25, owner: "an easy way to see
where the server's folder is"; `pages/servers/ServerFolder.tsx`) Under the live sentence, the server's folder: the path
in mono, shortened in the middle (the whole path on hover), with Open folder and Copy path; a remote or rented server
shows its host and the folder there, with Copy. Overview shows it too, labelled, and the `···` menu and the server
list's right-click menu have Open folder for a server on this PC.
- **overview**: the Console (above) and an aside: step p99 over the last minutes (tick stats), steps per second, max
  step, run by, port, admin endpoint, policy, game and Kiln versions, pid. A local server without Kiln gets a banner
  above them, "Kiln isn't installed" with Install Kiln (the same dialog as the menu; held, with "Stop the server to
  install it.", while it runs). The install's toast adds "N changed files kept in backups" when it replaced Kiln files
  changed by hand. While the server runs with a web panel mod enabled, "Open web panel" (`admin_open_web_panel`)
  opens it in the browser, signed in as the owner. The mod is Kilnwarden (`kilnwarden`) or, before its rename, Kiln
  Web Admin (`kiln-webadmin`, the 0.1.0 test builds; launchers 0.2.0-dev.31.2 to 31.13 know only this id); with both
  enabled the button is the same (Kilnwarden stays off by itself and says so in kiln.log, and the old copy's panel
  opens). `pages/servers/webPanelMod.ts`. (0.2.0-dev.31.19) When Kilnwarden names its own address on the internet
  (hosted access `https://<name>.kiln.nexus`, Kilnwarden 0.1.4) and the launcher's quick check of it passes, the panel
  opens there; the status says so, with "Open on this computer instead" beside it. When the check fails it opens on this
  computer and the status says why ("didn't answer in time", "isn't ready for the launcher's sign-in").
  (0.2.0-dev.31.20) Under the buttons, the server's "Always open the web panel on this computer" switch (off by default;
  kept in the launcher's data folder, `web-panel-settings.json`, for local and remote servers): while it is on, Open web
  panel opens the panel on this computer and never checks the hosted address. Its one line says why someone would want
  it: hosted addresses go through frostdev.io's relay (encrypted end to end), and this computer's address only works
  from this computer.
- **logs**: the shared LogsFor (kiln.log, the game log, proxy.log, mod logs). **ticks**: the tick stats.
- **settings**: `enshrouded_server.json`: name, slots, port, chat, preset, every difficulty setting (the game's
  ranges, minutes stored as nanoseconds), user groups (passwords unique, permissions, reserved
  slots), bans. Validated; only the values that change are written, every other byte stays (layout, `4.000000`, unknown
  keys, a BOM, line ends). Refused while the server runs (the game rewrites the file). (0.2.0-dev.32.2) Rights go under
  the game's own keys (`canKickBan`, `canAccessInventories`, `canEditWorld`, `canEditBase`, `canExtendBase`); Kiln up to
  0.2.0-dev.32.1 wrote `CanKickBan`.., which the game never read (it then used its defaults: canEditWorld on, the rest
  off). Such a key alone is shown under the game's key and moved there by the next save of the groups or local start;
  beside the game's key the game's wins, the page asks the player to check each group's rights, and the next save of
  the groups drops the old key. A save sends of each group only what changed on the page (the file keeps the rest, a
  hand edit included); it is refused when a key it changes is written twice in the file, or when a group the page read
  is gone from the file.
- **configs**: while the server runs, the live configs (admin ops `config_list`, `config_set`, `config_reload`: Kiln
  checks each change and applies it at once, except entries marked Restart); while it is stopped, the shared
  ConfigEditor on `{server: id}` (offline JSONC edits).
- **mods** (0.2.0-dev.32.25, owner: "a simple 'add from library' where you can drag mods in and out and manage
  them"; `pages/servers/ServerModsPage.tsx`, `ServerModsPanes.tsx`, `serverModsModel.ts`, `serverModsFlows.ts`,
  `kiln_manage::server::{manage, effects}`). Two panes:
  - **The server's mods**: one table of every mod in the server folder the page knows (`kiln/mods/*` folders and `.kiln`
    packages, `kiln/native/*`, the engines' mods, switched-off ones under `kiln/disabled/`) and what the running Kiln
    says about each (admin op `mods`: state, tick cost, faults): icon, name and id, version, a `.kiln` badge, the kind
    when it is not Kiln, "Client only" for a mod made for the game client, and the warnings below as badges ("Skill
    costs", "Changes characters"). The flame switches a mod on or off for the next start (`server_mod_enable`: an empty
    `.disabled` file, or the package or engine copy moved into `kiln/disabled/<kind>/`). Clicking a row opens its facts
    below the list (`mod_reload`, `mod_unload`, `mod_load`, `mod_test` while the server runs; Close hides them, so the
    list keeps the room). Rows have checkboxes: the picked ones are switched on or off, removed, or dragged together.
  - **The Library**: the Library's mods with icons, a search and the version a server would get (`defaultVersion`, the
    server copy of a download that has both). Each says what it is to this server: nothing (not there yet: Add), "On
    the server", "On the server: <version>" (Update), or "Not needed on a server" (made for the game client only, or a
    package for Enshrouded ModLoader; these sort last and can't be dragged). Plugin DLLs, EMF and XHL mods are not
    listed (a server folder does not take them from here).
  - **Drag in and out.** A Library mod dragged onto the server's pane goes on the server (a new one, or an update of
    the one there); a server mod dragged onto the Library comes off it. Picked rows go together. The drag is the page's
    own (pointer events, 5 px before it starts, so a click stays a click; Esc drops it): the desktop window's file drop
    is HTML drag and drop, which the Windows webview does not give pages for in-page drags. Files dropped from the
    desktop still go through the Add mods dialog below.
  - **Add / Update** (Library row, its button or menu: Add to <server>, Add another version..., Show in Library) and
    **Update to...** (server row menu) go through `server_mods_check` (the add's plan for Library entries: where each goes,
    `new`/`update`/`same`/`refused`, `live`, `byHand`, `effects`), then `server_mods_add`. "Update to..." and "another
    version" pick from the Library's versions as cards (version, when it came in, its side, the server's own marked).
    A copy put there by hand with that id is replaced only after a yes (`AddOptions.replaceByHand`), into the
    launcher's backups as a removal is (the result's `backup`); so are the other copies of a Kiln id (a folder and a
    `.kiln` of the same id, `alsoReplaces`). A running server loads a Kiln mod at once; a change that needs it stopped
    (an engine mod, a native mod's update) asks first (it disconnects the players), then runs as one flow: stop,
    change, start again (flow kind `mods`).
  - **Remove** (row menu, the picked rows' Remove, a drag out) never deletes: `server_mods_remove` moves each mod
    (folder, `.kiln` on or off, native or engine copy) into `<data>/backups/server-mods/<server>-<time>/`
    (`backup.json` + `files/<its path in the server folder>`), and the toast has **Undo** for 20 s
    (`server_mods_undo`; `server_mods_backups` lists them). The mod's settings and data (`kiln/config`, `kiln/data`)
    stay on the server. A running server unloads a Kiln mod first (`mod_unload`); when it can't let go of one,
    Kiln.Admin stages the removal for the next start (`update_remove`; Undo cancels it with `update_cancel`). A native
    or engine mod needs the server stopped: the toast offers "Stop, remove and start". A removed Kiln entry's staged
    update, rollback request, kept earlier version, probation and attempts go into the same backup, and a staged
    install of the same id is canceled when no copy is left (docs/kiln/staged-updates.md). A removal that stops part
    way keeps the record of what went into its backup (the error names it), so Undo puts that back too; Undo leaves in
    the backup whatever it can't put back because its place on the server is taken again (a mod, or a kept earlier
    version of it), with a note, and the backup stays until all of it is back. A copy put there by hand
    is removed after a yes (`RemoveOptions.byHand`). **Kiln.Admin** can't be removed or switched off (its menu items
    are greyed with the reason: it runs the launcher's live pages and Kiln's updates on the server and comes and goes
    with Kiln); neither can the files Kiln's receipt lists, and neither is replaced by a Library copy of it (an add of
    one is refused: "part of Kiln").
  - **`.kiln` packages** are mods like folders: listed, switched, updated, removed and put back. A folder and a
    package of one id on the server is a conflict: Kiln loads the folder (`folderConflict`, the row says "Folder
    wins"), and a banner over the list offers "Remove the package" (into the backups, with Undo).
  - **Right-click** on a server row (or its `...`): Switch on/off, Update to..., Remove, Show in files (the mod's file
    or folder selected in the file manager), Copy path, Copy id, Open its settings (Configs with its file picked),
    Open its log (Logs, Mods tab, its log picked), and while the server runs Reload, Unload, Load (or Try again for a
    failed one). On a Library row: Add to <server>, Add another version..., Show in Library.
  - **Match a profile...** (header): the player's profiles as cards, then `server_mods_match` (`manage::match_plan`):
    what goes on (adds and updates of the profile's enabled mods a server runs), what comes off (the server's mods not
    in the profile, or off in it; never Kiln.Admin), and as notes what is there already, what players only need, and
    what can't go on a server. Each change is a row with a switch; Apply runs the ticked ones (removals into the
    backups with Undo, then the adds). When the server runs and a change needs it stopped (a native or engine mod), Apply
    asks first ("Stop, apply, start again": players are disconnected until it is back), then runs the change as one
    flow; Cancel changes nothing. A server-only mod (Kilnwarden and the like:
    profiles for players rarely have it) starts unticked when it would come off.
  - **What a change does to players' characters** (`server::effects`, work-2d 12-06: the owner's server lost
    free-airborne-architect and both players' talent trees were reset at their next join). Each server mod and each
    add's plan carries `effects`:
    - `skillCosts`: the mod changes what skill nodes cost: a data pack's `skills` section with `costs`
      (`{"skills": {"0x4475e8dd": {"costs": 0}}}`), a `skills` registry edit of `cost`, or code that sets
      `PlayerRules.SkillCost` (Kiln.Rules), edits a skill node's `Cost` through the registry (`SkillNodeEntry`), or
      edits the skills' `costs`; read from its JSON and DLLs (a `.kiln`'s
      entries, never extracted). Removing or switching off such a mod asks first: "Players whose talent trees rely on
      this mod's cheaper skills will have their whole tree reset by the game when they next join." "Keep the mod" is
      the first button; with other mods in the change, "Keep <mod>, remove the rest".
    - `changesCharacters`: the mod changes characters (or, since 0.2.0-dev.32.27, the world) when players join; the
      text is what it does. The mod says so itself with `joinEffects` in its `kiln.mod.json`
      ([manifest.md](../modding/manifest.md#joineffects), 0.2.0-dev.32.27), read from its folder or from inside its
      `.kiln`: `changesCharacters` is its `description` (the English text, or "It changes the characters of the
      players who join." / "It changes the world when players join." when it gave none), `changesCharactersIn` the
      same text in the other languages it wrote (tag as written -> text; the page shows the language of the launcher,
      then its main language, then English), `changesWorldOnly: true` when it declares `world` and not `characters`
      (the asks then say the world: "{name} changes the world when players join", the badge "Changes the world").
      For a mod whose manifest has no `joinEffects` a short built-in list answers, `effects::CHANGES_CHARACTERS`:
      `kiln-kindred-flame` (Kindred Flame merges the world's shared progression into each joining character); the
      manifest's own words come first. Adding or switching on such a mod says what it does and asks first; with other
      mods in the change, "Add only the others". Adding a mod that raises skill costs asks nothing (owner, 12-06: the
      skill-cost ask is for taking such a mod away or switching it off).
    The backend checks the same on the mod's files (`server_mods_add`, `server_mods_remove` and `server_mod_enable`
    (`manage::switch`: off for skill costs, on for characters; a switch that changes nothing asks nothing) refuse with
    `consent_required`, detail `{byHand, skillCosts: [{id, name, where}], changesCharacters: [{id, name, what, whatIn?, world?}]}`,
    until the options say yes), so a list that changed since the page read it still asks. In Match a profile both are warning rows under their change,
    and those rows start unticked. A rented server asks the same before its plan.
  - The page's head shows the server's folder (above): where the mods are.
  - **Add mods: drag and drop** (0.2.0-dev.31.31, Genshi; `pages/servers/ServerModsDrop.tsx`, `serverAddMods.ts`,
    `kiln_manage::server::add`). Archives, folders and DLLs dropped anywhere on the page (or picked with "Add mods",
    desktop app only) go to this server, not to the game: the page is marked `data-drop`, so the window's own drop
    (which adds to the game's profile) leaves it alone, and the veil says "Drop to add, into <server>'s folder". The
    Add mods dialog runs `server_mods_plan`: the Library's import and kind detection, the same as a window drop
    (`library::import`; a modpack file goes its own way, below), then one row per mod
    (kind and id; when one download holds a game copy and a dedicated-server copy, the server gets the server copy,
    `library::side_fit`) with where it goes, relative to the server folder, and what happens:

    | Kind | Goes to |
    |---|---|
    | Kiln | `kiln/mods/<id>` |
    | native | `kiln/native/<id>` |
    | EML | `kiln/eml/mods/<id>` |
    | ShroudForge | ShroudForge's mods folder (`mods/<id>`, `sfi_routing`) |
    | Shrouded Engine Tweaks | `shrouded_engine_tweaks/mods/<id>` |
    | Enshwick, Flame, Shroudtopia | `mods/<id>` |
    | Greeneye, shroudlink, Ember | `greeneye/<id>`, `shroudlink_mods/<id>`, `ember/mods/<id>` |
    | a switched-off engine mod's update | `kiln/disabled/<kind>/<id>` (it stays off) |

    `new`, `update` (the launcher's copy of another version: "Replaces 1.1.0"; a switched-off copy stays off), `same`
    (this exact copy is there), or `refused` with the reason: made for the game client only (the manifest's side
    `client`; a DLL dropped without a native.json counts as one), a package for Enshrouded ModLoader (client only), a
    Kiln plugin DLL or an EMF mod (not placed on servers from here), an XHL companion (a profile places those), a
    folder put there by hand with that name, another mod's folder, or an engine folder changed on the server.
    Nothing in the server folder changes until Install.
  - While the server runs, each mod that goes in says how the server takes it (`live`): `hot`, a Kiln mod, loaded
    now (`mod_load`, or `mod_reload` for an update); `restart`, a new native mod, placed now and loaded at the next
    start (the result's toast has Restart); `stop`, an engine mod (engine plugins read their files directly) or a
    native mod's update (its DLL is loaded), which must not change while the server runs. With a `stop` mod the
    install is one flow, as a running server's Kiln update is: stop, install (`server_mods_add`), start again (flow
    kind `mods`, in the server's activity and the Recent list).
  - `server_mods_add` installs the confirmed entries (`control::sync_add`): each copy is checked against the Library
    entry's kdh1 first, staged next to the target, then swapped in (a `.disabled` flag is kept), and gets
    `.kiln-source.json` (`{format, library: {kind, id, version, hash}, synced, by}`, how the page tells the launcher's
    copies from ones put there by hand); nothing else in the folder changes. The plan is checked again first: one
    refused entry, or a `stop` entry while the server runs, refuses the whole list and nothing is written. (Up to
    0.2.0-dev.32.25 the page also had "Sync from the library", which made the folder the profile's; Match a profile
    replaces it, with every change shown and ticked first. `server_mods_sync` stays as a command, and since
    0.2.0-dev.32.25 goes through `server::manage::exact` as a pack does: no plain delete, asks first, Undo.)
  - The player's own profile: a mod players need (`clients: "mod"`) is offered as "Also add <mod> to <profile>"
    (on by default: players need it to join), and a client-only mod as "Add <mod> to <profile> instead" (off by
    default). Both use `library_add_to_profile` on the game's active profile, with the drop's game copy
    (`profileEntry`); without an active profile the dialog says to load one on Play.
  - **A modpack dropped on a server** (0.2.0-dev.32.3, Genshi; owner: "modpack onto a server = server-side mods
    only"). A Crucible pack (`.kilnpack`, format 2) brings the mods a server runs: those its index does not mark
    `env.server: "unsupported"`, optional ones as the pack has them by default, and only those go into the Library.
    They join the plan as any dropped mod (rows marked with the pack, `pack`), so every refusal above applies, and the
    install is the same addition (`server_mods_add`: never removes the server's other mods; not Pack Studio's
    publish to a server, `pack::install_server`, which makes the launcher's mods on the server exactly the pack's).
  - **A pack put on a server** (Pack Studio's "Put on a server", `pack::install_server`; 0.2.0-dev.32.25): it now backs
    up and asks, as this page does. The launcher's mods the pack leaves out come off through the same removal
    (`server::manage::exact` → `remove`): into the launcher's backups with an Undo record, Kiln.Admin's staged state of
    them with them, Kiln.Admin and Kiln's own files never; copies put there by hand stay. Before anything changes, the
    dialog's preview lists what goes on and what comes off (mods that change skill costs marked), and the change asks:
    taking off a mod that changes skill costs ("Keep <mod>, put the pack on" first: a declined removal stays on the
    server), adding a mod that changes characters or the world when players join (a mod's `joinEffects`; kiln-kindred-flame), replacing a copy put there by
    hand, and stopping a running server (a flow: stop, put on, start). Without the yes the backend refuses with
    `consent_required`. The result toast has Undo for the mods that came off. A pack whose change needs none of these
    goes on as before. The players' side
    is the pack itself: no "Add to my profile" offer for a pack's mods. A server's modpack for its players (a `.zip`
    with a format-1 `kiln-modpack.json`) brings the mods it carries the same way. Per pack the dialog shows (`packs`,
    `packSkipped`):
    - what stays off the server, grouped, each mod with its icon and name (the id on hover): client-side mods
      ("players install these with the pack": `env.server` unsupported), mods that can't go on a server (refused
      by the plan: the manifest's side `client`, EMF, XHL, another tool's package; with the reason), mods not in this
      file, optional mods the pack has off;
    - "This pack file was made for players" when mods a server runs are missing from the file (Crucible's download
      assembles a pack for game clients and leaves out server-only mods; a format-1 modpack only ever holds what
      players need): get the server pack from its author, or make it in Pack Studio;
    - what a drop does not apply (`notApplied`): the pack's game settings, its config files (overrides for both sides
      and the server) and its own data changes (the pack layer, `pack.<id>`). Only the mods go on the server; the
      players' modpack is not built either (Modpack page). In the code this is one function (`server::add`
      `pack_extras`), the seam for a later "also apply its server settings" choice.
    An unpacked modpack folder is left out ("drop the modpack's file itself"); a pack that can't be read (not a zip,
    a newer format, a hash that does not match) is left out with the reason and the rest of the drop goes on. A
    rented server gets the same plan (`rented_drop_plan`); a remote SSH server stays refused as below.
  - A remote server has no folder here: the page says so (its SSH host) and the drop changes nothing. With
    Kilnwarden running there (the live mods list), "Open web panel" opens its panel, whose Mods page takes dropped
    zips from Kilnwarden 0.1.5 on (staged for the next start); without it, copy the mods into its `kiln/mods` there.
- **backups**: Kiln.Saves backups (`kiln/backups/<stamp>-<name>/`, made with the admin op `backup_create` while the
  server runs: consistent, right after a save) and kilnctl tarballs (`<backup_dir>/<id>-savegame-<stamp>.tar.gz`,
  savegame + kiln/data, made when the server is stopped or has no admin). Restore when stopped: the current save and
  `kiln/data/worlds` move to `<backup_dir>/before-restore-<stamp>/` first. While running, a Kiln.Saves backup is staged
  for the next start (`backup_restore`); tarballs need a stopped server. Steam servers keep tarballs in
  `<data>/backups/servers/<id>/`, never inside the Steam library. Since 0.2.0-dev.32.9 a third kind, marked "before
  mods off": `<backup_dir>/<id>-before-mods-off/<stamp>/`, made by a start whose world loads without Kiln's mods
  ([dedicated-servers.md](../dedicated-servers.md#a-start-without-kilns-mods-backs-up-the-world-first-020-dev329)).
  It is restored only with the server stopped, file by file and all or nothing, after a backup of what it replaces
  (listed as `before-restore-<stamp>`). Since 0.2.0-dev.32.14 a fourth, marked "before a new game version":
  `<server>/kiln/backups/new-build/<stamp>-<build>/`, made by Kiln's core at the first start of a server build it has no
  verified record of, whoever started the server
  ([dedicated-servers.md](../dedicated-servers.md#a-new-game-versions-first-start-backs-up-the-world-first-020-dev3214)),
  restored the same way (what it replaces is listed as `new-build-before-restore-<stamp>`).
- **modpack**: [modpacks.md](modpacks.md).
- **admin/**: the admin pages over `AdminHub` ([admin-pages.md](admin-pages.md)).

## Rented servers

A server at a game host (GTXGaming, G-Portal, HostHavok, Apex, Bisect and the like) that the host runs, and that the
player reaches only through the file access the host gives: SFTP (Pterodactyl-based panels, often port 2022), FTPS with
explicit TLS (`AUTH TLS`, usually port 21), FTPS with implicit TLS (usually 990), or plain FTP. Asked for by
AlphaNovaLight (0.2.0-dev.31.33). Code: `crates/kiln-manage/src/rented/**` (feature `rented`), records in
`crates/kiln-manage/src/server/rented.rs`; commands `launcher/src-tauri/src/commands/rented.rs`; pages
`launcher/src/pages/servers/{RentedLink,RentedServer}.tsx`, `rentedApi.ts`.

**Linking** (Servers, "Link a rented server"): a name, the connection type, host, port (the type's default until the
player types another), user name, password (SFTP: or an OpenSSH key file and its passphrase), and the game folder as the
host's file manager shows it (`/` when the login starts there, an absolute path, or one relative to the login's folder).
Optional: the host panel's address (shown as a button) and a speed limit in KiB/s. Plain FTP needs the player's
"I understand" (the password and files travel unencrypted). Link tries the connection first and says when the folder
shows neither `enshrouded_server.exe` nor `enshrouded_server.json` (Link anyway). Reading a linked FTP/FTPS server
requires the game folder and, in it, `enshrouded_server.exe` or Kiln's record of a server start there
(`kiln/state/boot.json` with side `server`: Kiln writes it only beside the running server's own .exe), for hosts whose
login hides the .exe (G-Portal, 0.2.0-dev.32.24). A Kiln receipt alone is not enough. A missing optional mod folder
does not stop the read.
The record: `<data>/servers/<id>.json` (runner `rented`, no folder) and
`<data>/servers/rented/<id>/connection.json` (`RentedSpec`: host, port, protocol, user, auth kind and key path, dir,
pin, plainOk, limitKib, panelUrl), never the password.

**The password** goes to the system keyring with "Keep the password" (Linux: the Secret Service through `secret-tool`,
attributes `application=kiln-launcher service=kiln-rented server=<id>`, the secret on its standard input; Windows:
Credential Manager, `Kiln Launcher/rented/<id>`). Off, or without a keyring, it stays in the launcher's memory until it
closes, and the page asks for it again (`auth_failed` with `detail.needSecret`). It is never written to a file or a log;
removing the server forgets it.

**Keys and certificates** (trust on first use, as ssh's known_hosts, but Kiln's own pins; a changed host, port or
protocol drops the pin, a changed login does not: the key is the server's): an SFTP host key is always
checked against the pinned `SHA256:` fingerprint. An FTPS certificate a public CA vouches for (the roots rustls ships)
passes; one nobody vouches for (self-signed, as many game hosts' FTP servers use, expired, made for another name) fails
the connection with `consent_required` and `detail.trust` {kind, fingerprint, what, reason, was}. The page shows the
fingerprint and the reason; Trust pins it (`rented_trust`, or the spec's `pin` while linking). A pinned key or
certificate passes by its fingerprint only; any other one, also one a CA vouches for, is refused again with the one
trusted before (`was`), and the page says to ask the host first. A certificate a CA vouches for is not pinned (they
are replaced every few months): if one is later replaced by a self-signed one, the page shows it as "not known yet",
not as "changed". The kept password goes only to the host, port, protocol and login it was kept for: a test of an
edited connection asks for it again.

**What the launcher writes there.** Inside `kiln/` and `mods/` only, plus the game folder's `dinput8.dll` while Kiln is
installed (`rented::transport::may_write`). It deletes only what it renamed to a `.kiln-up-`, `.kiln-old-` or `.kiln-rm-`
name first, and a mod's `.disabled` switch (`may_delete`): nothing live is ever deleted by its own name. The one
exception (0.2.0-dev.32.18): putting back a change on a host that refuses the `.kiln-rm-` name, what that same change
uploaded under its own name inside `kiln/` or `mods/` (the journal's `Stored` step: nothing was there before it) is
deleted under that name (`may_delete_stored`); never in the game folder itself. Engine mods
whose server folder is elsewhere (EMF's `emf/mods`, Shrouded Engine Tweaks', GreenEye's, Shroudlink's, Ember's) are
refused with the reason; place those by hand.

**How a change works** (no second copy of the Mods page's logic):
1. A pull brings the mirror `<data>/servers/rented/<id>/mirror` to the host's state: `kiln/mods`, `kiln/native`,
   `kiln/eml/mods`, `kiln/disabled`, `kiln/kept-mod-files`, `mods`, and the single files `kiln/.install.json`,
   `kiln/state/server-library.json`, `boot.json`, `mods.json`, `kiln/kiln.json`, `dinput8.dll` and Kilnwarden's
   `launcher-endpoint.json`. Only files whose size or listed time changed are fetched again (an FTP server without
   MLSD lists times to the minute only: a change of the same size within the same minute by someone else is not seen
   until the next one; what the launcher itself just wrote is always fetched again). Links on the host are never
   followed: SFTP asks without following them, FTP's Unix listing (`ls -l`) says which entries are links, also on
   servers whose MLSD gives a link the type of what it points to; removing a mod folder with a link in it removes the
   link only.
2. The plan: the mirror is copied aside (its times kept), and the Mods page's own code runs on it as on a server on this
   PC: `server::add::add` (a drop's confirmed entries, the Library's copies and markers), `control::set_enabled`,
   `control::remove_folder` (one folder, hand-placed ones too: the backup keeps a copy), or a backup put back.
   `rented::plan::diff` compares the two in whole units (`kiln/mods/<x>`, `kiln/disabled/<kind>/<x>`, the engine
   receipt): add, replace, remove, move (an engine mod switched off or on), switch on or off. Anything else is refused.
   The player sees the list, the upload size and the notes; nothing on the host has changed.
3. Write (`rented_apply`, the plan's id): the host must still list what the plan was made from (else: review again).
   A backup of every unit the plan replaces or removes goes to `<data>/backups/rented/<id>/<stamp>-<plan>/` first
   (Backups of changes: Put back plans it again). Then the push: every new or changed unit uploaded beside its place as
   `.kiln-up-<r>-<name>` (each file's size checked); then renames only, each written to the local journal before it
   runs: the old unit to `.kiln-old-`, the new one into place; a removed one to `.kiln-rm-`; the engine receipt last. A
   failed step puts every earlier one back, in reverse ("Nothing on the server changed"). Putting a step back looks at
   the host first, so a step the journal names but that never ran (the launcher stopped between the two) or one put
   back already is left as it is, and a staged copy that was swapped in and moved back is deleted with the others. Then
   the parked trees are deleted; files a running Windows server keeps open stay listed and go at the next change. A
   launcher that stopped in the middle finds the journal at the next connection: a swap that did not finish is put
   back; once the swap is done, only the cleanup is finished. Putting back takes back whatever stands where the change
   put a unit, so a put-back still to finish (the connection broke during it) says not to start the server or upload
   those files by hand until it has (0.2.0-dev.32.18): a copy uploaded by hand meanwhile would be taken back too.
   A host that refuses a temporary name (the STOR of a `.kiln-up-` copy, or the RNTO into place, answered 550/553;
   0.2.0-dev.32.18, a G-Portal server) gets that unit, and every one after it, uploaded under its own name in the swap
   instead, journaled too (`Stored`: put back by moving it to a `.kiln-rm-` name and deleting that; the game folder's
   `dinput8.dll` is parked in `kiln/`). A host that refuses the `.kiln-rm-` name too gets the same fallback when the
   change is put back: inside `kiln/` and `mods/` the unit is deleted under its own name; the game folder's
   `dinput8.dll` is never deleted or parked beside itself: when the change moved an old copy aside, that copy is
   written back over it (downloaded, then uploaded whole under its own name), and a new one with no old copy stays
   ("Every step was put back except dinput8.dll: …"; the error's detail lists it as `kept`). A refused RNTO into place
   comes out of the journal at once (the host answered: nothing moved), so a file that appeared there meanwhile ("550
   exists") ends the change, put back, and is left alone. The server's `<data>/servers/rented/<id>/host.json`
   (`rented::quirks`) remembers a host that refuses temporary names once a file whose temporary name it refused went
   up under its own name (a file refused under both names, or a race like the one above, teaches nothing): its later
   changes upload every unit that way from the start, and a Kiln plan's notes say to stop the server first. It is
   learned again after a launcher update (`learnedBy`: what another launcher version learned is not used), so the first
   change after an update offers temporary names again; a host that still refuses them costs one refused upload, which
   falls back at once. A connection changed to another host, port or protocol forgets it (as it forgets the pinned
   key); removing the server forgets it too.
4. The mirror is pulled again. The plan's notes say to restart the server from the host's panel; native and engine
   mods, and Kiln, need the server stopped there first (the plan's "The server is stopped in my host's panel").

**Kiln itself** (`rented::kiln`, `rented_kiln_plan`): from a runtime bundle on the Runtime page, the components the
installer picks for a server (`install::resolve_components`: the receipt's, plus new defaults), without any `.exe`
(rented hosts refuse them, a server never runs them: the server pack leaves them out too). Only files that differ from
the receipt go up; config files only when missing. A server unzipped by hand (no receipt) gets every file, and its
`kiln/dotnet`, `kiln/host`, `kiln/services`, `kiln/sigdb` end up exactly the new version's. Each new file is uploaded to
`kiln/.kiln-up-<r>/`, then, journaled: each old file moved to a backup folder under a temporary name in
`kiln/backups/` (renames only), the new one moved into place, `dinput8.dll` second to last, the receipt
`kiln/.install.json` last; the journal records that these steps may move `dinput8.dll`, so putting them back after an
interruption may too. Once all are in, the backup gets its name `kiln/backups/rented-<stamp>-<r>/` (a failed install
leaves none), and the two newest such backups are kept. On a host that refuses a temporary name (step 3 above), that
file and the ones after it go up under their own names in the swap, in the same order; a file the host refuses under
its own name too ends the install, put back whole, with the file and the FTP step named ("The server refused
kiln/plugins/…: upload the server pack by hand, or ask your host"). The check before the write compares the host's listing with
the plan's listing, so hosts whose listing has minutes only (vsftpd) compare alike. Another loader's `dinput8.dll` (ShroudForge, EMF, ...) is never replaced:
the page says to install Kiln by hand from the server pack's KILN-SERVER-README.txt.

**Transfers.** One connection at a time. Passive FTP only (EPSV, else PASV), data connections only to the address the
control connection reached (a PASV reply's address is ignored), binary, the data connections resuming the control
connection's TLS session (vsftpd's `require_ssl_reuse`, FileZilla Server's session resumption). Listings: MLSD where the
server has it, else `LIST -a`/`LIST` in the Unix or DOS form, and the dot names the mod logic reads asked for by name
on servers that hide them. An upload or download that breaks off goes on where the host's copy stopped (REST/APPE,
SFTP offsets) after a reconnect (a host that refuses to go on with a staged copy gets it again whole); a transfer or
listing is tried up to 6 times with pauses of 2, 5, 10, 20 and 40 s once a data connection of the session went through
(SFTP: always), anything else 3 times with 1 and 3 s (6 once the host then limited the session, and every operation 6
times from the start of a session whose server the host limited last time); FTP's 421, 425, 426, 450 and 451 answers
count as "try again". A host whose very first data connection never opens (passive ports blocked: a setup problem, not
a limit to wait out) gets the 3 ordinary tries, so a status read or a connection test shows its error in about 50 s
instead of about 3 minutes. A data connection that fails
(a time-out, or 421/425/426: G-Portal's one passive port stopped answering after a few hundred quick files) makes the
FTP client leave a gap between data connections from then on: 500 ms, doubled at each further failure, at most 4 s;
`host.json` keeps it and the server's next session starts at half of it (a session none of whose data connections went
through teaches no gap: what was kept only halves). FTP's stream mode cannot carry two files on
one data connection (FileZilla opens one per file too); FileZilla gets through such hosts by trying a failed file
again after a pause and moving failed files to its "Failed transfers" list. A login is never tried again by a retry, whatever the answer (hosts lock accounts after failed tries):
a refused one asks for the password; over SFTP the server's methods are asked first, so the password is sent once
(as a password, or as the answer to a prompt). The speed limit caps both directions.

**The page's errors** say what was being done (0.2.0-dev.32.18): "Could not reach the server" only when the
connection itself failed (`network`, `timeout`); otherwise "The server's files could not be read" (a status read),
"The change could not be planned" (a plan, a drop's first step), "The change was not written" (a write, whatever the
cause), and "The key was not saved" (Trust: it only saves the record on this PC). The message under it is the backend's.

**No process control.** Start, Stop and Restart are refused for a rented server (`run::refuse_rented`); its status is
`unknown`. The page links the host's panel when the player gave it, and names Kilnwarden when it is installed there,
with a button to its own address when its `launcher-endpoint.json` has an https `public` one.

**Per host** (generic: check your host's panel):
- Panels built on Pterodactyl (and its forks) give SFTP, usually on port 2022, with the panel's user name (often
  `name.serverid`) and password; the game folder is `/`.
- Hosts that give FTP usually name it in the panel's "FTP access" or "File access" page, with port 21 and a user name
  of their own. Try FTPS (explicit) first: most offer it with a self-signed certificate, which the launcher shows to
  be trusted once. Plain FTP only when the host has nothing else.
- Hosts that refuse `.exe` uploads: Kiln's install leaves them out, as the server pack does.
- Hosts that refuse some file names or limit connections (G-Portal: one STOR answered 550 permission denied, data
  connections on its passive port timing out): the launcher uploads under the final names and paces its data
  connections, as above; a file the host refuses under its own name is named in the error, with the server pack as the
  way around.
- Some hosts keep files open while the server runs (Windows hosts): stop the server in the panel before a Kiln update,
  a native mod or an engine mod. Kiln loads Kiln mods from memory, so their DLLs are not held open, and their folders
  can usually be swapped while the server runs (they load at the next start); whether a Windows host allows the folder
  rename then has not been seen yet. If it refuses, the change is put back and the plan says so: stop the server first.

Tests: `crates/kiln-manage/src/rented/tests.rs` and the modules' own (a fake host: scope, resumes, plans, push, rollback,
journal, leftovers), `tests/rented.rs` (the whole flow on a folder host, Kiln from a bundle), `tests/rented_live.rs`
against local SFTP (password, key), FTPS explicit and implicit and FTP servers (`tools/rented-test/run.sh`: Debian's
openssh-server and vsftpd in a container on 127.0.0.1, removed after), `tests/rented_ftp.rs` (a small FTP server in
the test on 127.0.0.1: one passive port, a name filter, refused data connections and a passive port that stops
answering, each counted rather than timed; no Docker), `launcher/unit/rented.test.ts`,
`launcher/tests/rented-server.spec.ts`.

## Admin sessions
`AdminHub` (`kiln_manage::admin::hub`, held in a process-wide OnceLock by `commands/admin.rs`): one session per server,
its id stable across reconnects. `admin_connect(serverId, transport)` returns the existing session when there is one.
Transports: `tcp` (endpoint.json + admin-token on this machine), `file` (the file bridge; state.json polled into
`state` pushes), `ssh` (remote: endpoint and token over `ssh cat`, then a `ssh -N -L` tunnel), `auto` (local: tcp, else
the file bridge when its state.json is fresh; remote: ssh; an auth failure never falls back). An `auto` session on
the file bridge keeps looking at endpoint.json: when Kiln.Admin answers a handshake there (the server was still
starting, or another mod answers the bridge folder too), the session closes with `retry` and comes back on tcp. The
lists of a `state` push (`players`, `deaths`, `combatDeaths`) reach the pages as arrays whoever wrote them: the
Emberwatch Lua mod writes an empty one as `{}`. Events, as
`kiln://admin {session, serverId, event}`: `push {topic, seq, data}`, `ready {transport, ops, topics}` after every
(re)connect, `closed {reason, retry}` (`retry: true`: the hub reconnects with backoff 1, 2, 4 ... 30 s and re-subscribes
every topic; `false`: final, after admin_disconnect or an auth failure), `error {message}`. `admin_call` errors:
`not_found` (no such session), `admin_unavailable` (reconnecting), `op_failed` with the op's text and
`detail {op, transport, kapCode}`, `busy`, `timeout`.

## Tests
- After a launcher restart (0.2.0-dev.32.14): `cargo test -p kiln-manage --features server,admin --lib server::adopt`
  (adoption by pid, program and start against a fake process table: a reused pid, another folder, a 32.13 state file,
  rights, Keep running), `server::tests::` `a_server_the_launcher_started_is_its_own_again_after_a_restart`,
  `a_server_running_from_the_folder_without_a_record_is_said_plainly`,
  `an_earlier_launchers_run_is_taken_back_only_when_it_started_before_the_heartbeat`,
  `another_process_in_the_recorded_runs_place_and_keep_running` and
  `a_launcher_leaving_records_the_run_it_started_for_the_next_one` (Linux: a forked child named like the server in a
  scratch folder, never a real server), `proc::tests::windows_finds_own_exe_by_image_path` (Windows: the record's facts
  on a helper process), `bun test unit/server-still-running.test.tsx` (the notice).
- Supervision: `cargo test -p kiln-manage --lib server::supervise` (restarts on the marker and after crashes, one
  backoff and limit for both, never after a deliberate stop or a stop that logged the shutdown, a Restart whose stop and
  start end between two looks, a failed start, systemd's servers, the update request, the settings and state files, the
  SteamCMD location checks), `server::run::restart_tests` (`kilnctl run` updates before its exit 75 when asked); the
  launcher's `cargo test --lib supervise`; Kiln.Admin.Tests' `SupervisorTests.cs` (restart support from the heartbeat,
  supervisor_get/set, backup_delete's checks); Playwright `tests/steamcmd-setting.spec.ts` (the Settings row, mock).
- `cargo test -p kiln-manage --all-features --lib admin:: modpack server::`: KAP client against an in-process mock
  (handshake, wrong token, impostor server mac, concurrent calls, pushes, pings, hub reconnect + re-subscribe, file
  bridge fallback), modpack build determinism / verify / tamper refusal / download, settings validation, A2S parsing,
  ssh quoting.
- Ignored lab tests: `KILN_LAB=<lab> ... -- --ignored lab_` (the client against a real Kiln.Admin, TCP vs file bridge;
  offline required[] equals the server's), `KILN_SSH_HOST=<alias> ... lab_ssh_tunnel` (a real tunnel), and
  `server::tests::lab_instance_lifecycle` (create with reflink + SteamCMD, start, A2S, refusals while running, stop,
  settings edit, backup; run the test binary directly with `XDG_CONFIG_HOME`, `XDG_STATE_HOME`, `KILN_DATA_DIR` pointing
  at scratch folders, since mise's cargo shim reads its trust store from `XDG_STATE_HOME`).
- Drag and drop onto a server: `cargo test -p kiln-manage --features full --test server_add` (each kind into its server
  folder, refusals, a running server's needs, a two-copy download, remote servers; modpacks: a .kilnpack's server mods
  only with the rest listed, a pack made for players, a format-1 modpack, an unreadable pack), `bun test
  unit/server-dragdrop.test.tsx` (the drop zone, the plan's rows and choices, a pack's section),
  `tests/server-dragdrop.spec.ts` (the page on the mock, a .kilnpack drop).
- The Mods page's panes (0.2.0-dev.32.25): `cargo test -p kiln-manage --features full --test server_mods_manage`
  (removal into the backups and Undo for folders, `.kiln` on and off, native and engine mods, by-hand copies, a Kiln
  entry's staged state, Kiln.Admin and receipt files refused, the skill-cost and character asks, match a profile),
  `--test server_add` (by-hand replace, the other copies of an id), `--features full,rented --test rented` (a rented
  `change`), `--lib server::effects`; `bun test unit/server-mods-panes.test.ts` (the Library's states, paths, the asks,
  Match a profile's defaults); `tests/server-mods-panes.spec.ts` (drag in and out with Undo, right-click menus, the
  skill-cost and character asks, Match a profile's warning rows, the server folder, a rented server's ask).
- `tools/nettest/kaptest.py --lab <lab>`: the server side of KAP/1 (37 checks), including every op over TCP against
  the file bridge.
- Console and windowless starts: unit tests `server::console::`, `server::proton::`; ignored lab tests
  `server::tests::lab_console_windowless` (`KILN_TEST_SERVER_ID=<id>` with the scratch `XDG_*`/`KILN_DATA_DIR`, and
  `KILN_STEAM_ROOTS=<fake Steam root>` for a steam copy: start, capture from the marker, game-log levels, follow
  through the stop) and, cross-built, `server::tests_windows::lab_windows_windowless` (`cargo xwin test ... --no-run`,
  then the exe under Wine with `KILN_TEST_SERVER_DIR='Z:\...'`: CREATE_NO_WINDOW start, capture, Ctrl-C stop).
