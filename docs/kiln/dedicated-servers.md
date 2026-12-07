# Kiln on a dedicated server

This page is for server owners. It shows how to put Kiln on an Enshrouded dedicated server, check that it runs, add
mods, and take Kiln off again. You don't need to build anything.

## Pick your route

| Your server | What you download | How you install | Section |
|---|---|---|---|
| Rented (GTXGaming, G-Portal, ...): you only have FTP or a file manager | `kiln-server-<version>.zip` (the server pack) | unzip it into the server folder | [Rented server](#rented-server) |
| Your own Windows PC | the server pack, or the Kiln Launcher | unzip, or the launcher's Servers page | [Your own Windows PC](#your-own-windows-pc) |
| Your own Linux machine, no desktop | `kilnctl` + `kiln-runtime-<version>.zip` + the systemd units | `kilnctl` commands | [Your own Linux server](#your-own-linux-server) |

Where to get the files: each Kiln release on GitHub (frostdev-ops/kiln, Releases) and on frostdev.io has them. On
the Nexus Mods page, the server pack is the optional file **Kiln server pack**; kilnctl is in **Kiln runtime (manual
install)**.

## The server pack

`kiln-server-<version>.zip` holds exactly what a server needs and nothing for players' games:

| In the zip | What it is |
|---|---|
| `dinput8.dll` | loads Kiln when the server starts |
| `kiln/` | Kiln: its core, services, its own .NET runtime, the server's symbol files, Kiln.Admin |
| `KILN-SERVER-README.txt` | the short version of this page |

Unzipped into the folder with `enshrouded_server.exe`, it's a complete install. It is the same set of files that
`kilnctl deploy --bundle` installs on a server, byte for byte, minus the `.exe` files (checked on 0.2.0-dev.17: 380
files, about 117 MB unpacked, 50 MB zipped). It leaves out the client parts and the sample mod. Since 0.2.0-dev.18 it
also holds the parts that run EMF, EML, ShroudForge and Enshwick mods (default parts on both sides), so it is larger
than those dev.17 numbers.

**There are no .exe files in the pack**, so it uploads to rented hosts that block them (GTXGaming, G-Portal and
others do). Three files of the full runtime are left out, and a server runs none of them:

| Left out | Why the server doesn't need it |
|---|---|
| `kiln/dotnet/dotnet.exe` | Kiln's core starts .NET itself, through `hostfxr.dll`; nothing starts `dotnet.exe` |
| `kiln/dotnet/shared/Microsoft.NETCore.App/<version>/createdump.exe` | .NET's crash-dump helper. It only runs when you set `DOTNET_DbgEnableMiniDump`, which Kiln never does. If you do want .NET crash dumps on your own server, install the full runtime with `kilnctl` instead |
| `kiln/tools/eml-inspect/windows-x86_64/kiln-eml-inspect.exe` | the Kiln Launcher's and `kilnctl`'s archive check; the server never runs it |

The full runtime zip (`kiln-runtime-<version>.zip`) and the launcher still have all three.

Before you start, every route:
- Stop the server.
- Back up the savegame folder.
- Look for a `dinput8.dll` that is already in the server folder. That's another mod loader. Unzipping the pack
  replaces it, and that loader stops working. Keep a copy. `kilnctl bundle install` can keep the other loader running
  next to Kiln (it "chains" it); a plain unzip can't.

## Rented server

1. Stop the server in your host's panel.
2. Unzip the server pack on your PC. You get `dinput8.dll`, the `kiln` folder and the README.
3. Connect with FTP (FileZilla, WinSCP) or open the host's file manager.
4. Go to the folder with `enshrouded_server.exe`.
5. Upload `dinput8.dll` and the whole `kiln` folder into it. Keep the folders as they are.
   Some file managers can unzip: then upload the zip into that folder and unzip it there.
6. Start the server. Wait a minute.
7. Open `kiln/logs/kiln.log` and check it (see [Does it work?](#does-it-work)).

Things that can go wrong on rented hosts:

| You see | Why | What to do |
|---|---|---|
| no `kiln/logs/kiln.log` at all | the server didn't load `dinput8.dll` | check it sits next to `enshrouded_server.exe`, not in a subfolder |
| still no log, and the host runs Linux | some hosts run the Windows server under Wine; Wine needs `WINEDLLOVERRIDES="dinput8=n,b"` | ask the host's support to set it |
| the host deletes or blocks the DLL | some hosts don't allow custom DLLs | ask support; there's no way around it |

Known hosts:

| Host | Kiln works? | Why |
|---|---|---|
| GTXGaming | yes | AlphaNovaLight runs Kiln there (player report, 2026-11). |
| G-Portal | yes | Katzen_Opa runs Kiln there with the server pack of 0.2.0-dev.31.33 (the one without .exe files); the admin mod (Kilnwarden) loads too (player report, 2026-11). |
| Nitrado | no | Nitrado never runs custom DLLs uploaded to the server folder (a security policy), doesn't support outside mod frameworks, and won't set `WINEDLLOVERRIDES`. Confirmed by Nitrado's support, 2026-11-18. |

GTXGaming and G-Portal are players' reports (thank you, AlphaNovaLight and Katzen_Opa); we haven't run a rented server
ourselves. Tried another host? Please tell us how it went.

## Your own Windows PC

1. Install the dedicated server: Steam's **Enshrouded Dedicated Server** tool (in your Library under Tools), or
   SteamCMD (app 2278520).
2. Stop the server.
3. Unzip the server pack into the server folder. With Steam that's usually
   `...\steamapps\common\EnshroudedServer`.
4. Start the server as usual. Windows loads `dinput8.dll` from that folder by itself. No setting needed.
5. Check `kiln\logs\kiln.log`.

The Kiln Launcher can do this too: its **Servers** page finds Steam's server, installs Kiln, starts and stops it, and
has admin pages.

Honest note: Kiln's own tests of the server side run under Wine on Linux, not on a real Windows PC. A player has run
0.2.0-dev.26 on Windows Server 2022 with Windows 11 games and reports that it works (GitHub issue 23). If something
behaves differently for you, please report it.

## Your own Linux server

On Linux the server runs under Wine. `kilnctl` does the whole job: it installs the game with SteamCMD, makes the Wine
prefix, installs Kiln, and runs the server. It doesn't need Steam or a desktop.

You need:

| What | Why |
|---|---|
| `steamcmd` | downloads the server |
| GE-Proton (in a Steam `compatibilitytools.d` folder) or your distro's wine | runs the server |
| Linux 6.14 or newer, for `/dev/ntsync` | fast Wine sync; set `require_ntsync = false` in the instance file to run without |
| `python3`, GNU `tar`, `systemctl` | used by some commands |

From the release, put `kilnctl` in `~/.local/bin` (the systemd units expect it there; on GitHub the file is called
`kilnctl-<version>-linux-x86_64`) and keep `kiln-runtime-<version>.zip` somewhere. Then:

```sh
install -Dm755 kilnctl ~/.local/bin/kilnctl
kilnctl init myserver --dir ~/srv/enshrouded/myserver --port 15637   # the instance file
kilnctl install myserver                                              # the game, through SteamCMD
kilnctl prefix myserver                                               # the Wine prefix
kilnctl deploy myserver --bundle kiln-runtime-<version>.zip           # Kiln's server parts
kilnctl preflight myserver                                            # every check; fix what fails
kilnctl start myserver                                                # returns when the world runs
kilnctl status myserver
kilnctl stop myserver                                                 # saves, then stops
```

To keep it running and start it at boot, use the systemd units from the release (`kiln@.service`,
`kiln-backup@.service`, `kiln-backup@.timer`; on GitHub they come as `kiln-systemd-units-<version>.tar.gz`):

```sh
install -Dm644 -t ~/.config/systemd/user kiln@.service kiln-backup@.service kiln-backup@.timer
systemctl --user daemon-reload
systemctl --user enable --now kiln@myserver                # start now and at login
systemctl --user enable --now kiln-backup@myserver.timer   # optional: a daily savegame backup
loginctl enable-linger "$USER"                             # run without anyone logged in, start at boot
journalctl --user -u kiln@myserver -f                      # the server's output
```

More: [kilnctl.md](kilnctl.md) (every command and check), [linux-server.md](linux-server.md) (the Wine setup).

Running the server under Wine yourself, without kilnctl? Unzip the server pack the same way and start Wine with
`WINEDLLOVERRIDES="dinput8=n,b"`. Don't turn off `mscoree` in that variable: Kiln's .NET part needs it.

## Does it work?

Open `kiln/logs/kiln.log` after the server has started.

| Line in kiln.log | Meaning |
|---|---|
| `build <sha256>: verified` and `boot complete; handing control to the game` | Kiln passed the build check and completed boot; check nearby warnings for services or mods that failed to load. The sha256 is a long hexadecimal hash |
| `safe idle: build ... is not verified ... the game runs vanilla` | this Kiln doesn't know the build and the server's policy is `verified-only`: Kiln stays idle: nothing of Kiln's mods or loaders runs (see [Game updates](#game-updates)) |
| `build <sha256>: UNVERIFIED (dedicated server, policy ask)` | this Kiln doesn't know the build; under the default policy the server warns and runs with mods |
| `safe idle: no symbol definitions` | the server's symbol definitions are missing or could not be resolved |
| no kiln.log | `dinput8.dll` wasn't loaded: wrong folder, or Wine without the setting |
| `roster: the start is stopped (pid …, exit code 0x4B02): …` | the mods add more NPCs to the roster than this server can hold, so Kiln ended the start before the world loaded (the save is untouched). **Do not restart: it stops the same way.** Remove the mods the line names (or update Kiln), then start again. `kiln/state/roster-refused.json` says the same |
| `native: the start is stopped (pid …, exit code 0x4B03): …` | the mods' NPCs and quests could not be built at all (the line says what failed and names the mods), so Kiln ended the start before the world loaded (the save is untouched). **Do not restart: it stops the same way.** Remove or update the mods the line names, then start again; if it still stops, send `kiln/logs/kiln.log` to the mods' authors or to Kiln. `kiln/state/content-refused.json` says the same. One mod whose own quests have an error does not stop the start: that mod loads without them, and the log names it |
| `boot: the start stops … (exit code 0x4B01): …` | a mod whose boot content is required could not be applied; the same rule: fix the mod list, do not restart |
| `net: the game's network session looks stuck (the receive livelock): ...` | the game's packet pool is 98% full or more for 3 s (or 100 "acknowledge not stored" lines come in 10 s), so players freeze. Kiln repeats the line each minute and logs `net: the game's network session sends again after N s stuck` at its end. Since 0.2.0-dev.32.9 Kiln ends the game's receive step after 512 packets or 25 ms so acks and world updates keep going, but it cannot empty a pool that is already full: restart the server. See [network.md](network.md#the-games-session-watch-and-the-receive-budget); the numbers are in the `net` section of `kiln/logs/tick-stats.jsonl` ([architecture.md](architecture.md#tick-model)) |
| `net: receive budget off: not measured on this game build` | the receive budget runs only on the server builds it was measured on (27054986 and its hotfix 27094742, whose receive step is the same code, and 26430253); on another build the game's own step runs until a Kiln update measures it |

On Linux, `kilnctl status myserver` shows the same build line.

### When Kiln stops the start: no restart loop

Kiln ends a start on purpose, before any world loads, when the mod list cannot run without losing a world's progress.
The process then exits with a code that says so; restarting gives the same stop, every time:

| Exit code (Windows) | Seen by a Linux parent (Wine) | Why | Says more |
|---|---|---|---|
| 0x4B01 (19201) | 1 | kiln.boot: a required boot mod's content could not be applied | `kiln/state/boot.json` `boot` |
| 0x4B02 (19202) | 2 | kiln.knowledge: the mods' NPC roster cannot be held | `kiln/state/roster-refused.json`, `boot.json` `boot.stop` |
| 0x4B03 (19203) | 3 | kiln.knowledge: the mods' NPCs and quests could not be built at all (since 0.2.0-dev.29) | `kiln/state/content-refused.json`, `boot.json` `boot.stop` |

- **systemd**: the `kiln@.service` unit from the release has `RestartPreventExitStatus=1 2 3`. A unit of your own that
  has `Restart=on-failure` or `Restart=always` needs that line too. Under Wine these three statuses are not Kiln's
  alone: any other failure that exits with 1, 2 or 3 (a Wine or kilnctl error, a crash that happens to end so; a C runtime
  `abort()` can end with 3) also keeps the unit down instead of restarting it. So after a stop,
  read the last lines of `kiln/logs/kiln.log` (and `kiln/state/roster-refused.json`, `content-refused.json` or
  `boot.json` `boot.stop`) before you conclude it was Kiln's: no status alone proves it.
- **A hosting panel or a script that restarts a crashed server** (Pterodactyl and the like, a `while true` loop): tell
  it that exit status 1, 2 or 3 (19201, 19202 or 19203 on Windows) is a configuration error, not a crash: no restart,
  show the last `kiln.log` line to whoever runs the server. The same caveat: on Linux an unrelated failure with status
  1, 2 or 3 is kept down too, so the panel should show the log rather than assume. On Windows the whole code (19201,
  19202, 19203) is Kiln's.
- Kiln's own tools never restart on it: `kilnctl run` passes the status on and starts nothing again, `kilnctl start`
  waits for the world and reports the failed start, and the Kiln Launcher restarts a server only when you press Restart.

### Restarts from an admin tool

Since 0.2.0-dev.30.9 an admin tool (Kilnwarden, through Kiln.Admin's `server_restart`) can restart the server: a
countdown in chat, a save, then the same stop as Ctrl-C. Whether the server comes back depends on what runs it:
- **kilnctl's systemd unit** (`kiln@.service`): yes. `kilnctl run` exits 75 after such a stop, and the unit restarts the
  server 15 s later. A unit of your own needs `RestartForceExitStatus=75` for that, and `SuccessExitStatus=75` so it is
  not counted as a failure (`Restart=on-failure` alone also restarts on 75, but marks each one failed).
- **Anything else** (the Kiln Launcher, a hosting panel, a script): the server stops and exits 0, as after Ctrl-C. The
  admin tool says "restart: unknown" there and offers a stop instead. Start the server again from your host.

### What a slow start is doing

Since 0.2.0-dev.27 Kiln keeps `kiln/state/progress.json` up to date while the server starts: the step it is in, what
it works on and how far it got, and what every finished step took. It is rewritten whole a few times a second at most,
so reading it never disturbs the server, and it stops changing when the start is over: `state` is then `ready` (the
world runs with the mods loaded), `idle` (safe idle; `why` says why) or `failed` (`why`). A file whose `pid` is not
the running server's is from an earlier start.

```sh
cd /path/to/server
jq -r '"\(.state) after \(.atMs / 1000) s"' kiln/state/progress.json
jq -r '.steps[] | "\(.id)\t\(.tookMs // "running")\t\(.label)\(if .detail then ": " + .detail else "" end)\(if .total then " (\(.done) of \(.total))" else "" end)"' kiln/state/progress.json
watch -n 1 cat kiln/state/progress.json   # without jq
```

The step that has no `tookMs` is the one running; its `detail` names the service, plugin, mod or block being worked
on. The fields are in [launcher/contracts.md](launcher/contracts.md) (`schema/state-progress.schema.json`).

Asking for help: `kilnctl report myserver` (or the Kiln Launcher's Logs page, "Save report...") writes one zip with
these logs, Kiln's state files and a summary that names the usual causes; names, paths and addresses are replaced
([launcher/support-report.md](launcher/support-report.md)).

## Running the server: admin options

| Way | Where it works | What you need |
|---|---|---|
| Chat commands (`/help` in game) | everywhere | admin rights: a user group in `enshrouded_server.json` that may kick and ban, or a rule in `kiln/config/permissions.json` |
| The console folder | everywhere, also over FTP | write access to `kiln/control/console/` |
| `kilnctl cmd myserver <command>` | your own Linux server | kilnctl |
| The Kiln Launcher's server pages | a server on the same PC, or a Linux server it reaches over SSH (with kilnctl there) | the launcher; Kiln.Admin (in the server pack) |

**The console folder.** Put a text file ending in `.cmd` into `kiln/control/console/`. One command per line, the
leading `/` is optional, `//` starts a comment:

```
help
creative status
```

Kiln reads and deletes the `.cmd` file, then writes `<name>.result.json` next to it with the output. Use at most
64 non-empty, non-comment lines per file; later lines are skipped. Split larger batches into files. Results for
asynchronous commands can take up to 10 seconds; `"running": true` means a command is still running.
The lines run as the server console, with full rights. Over FTP, upload the file as `test.txt` and
then rename it to `test.cmd`: Kiln then never reads a half-uploaded file. Details: [commands.md](commands.md).

## Mods on the server

| Mod type | Where it goes |
|---|---|
| Kiln mod | `kiln/mods/<mod>/` (the folder with its `kiln.mod.json`) |
| Native Kiln mod | `kiln/native/<mod>/` |
| Other loaders' mods (EML, ShroudForge, EMF, ...) | need Kiln's part for that loader. The server pack has the server's default parts (listed in its README); for any other, install the full runtime with kilnctl (`--components`) or the launcher |

Restart the server after adding or removing mods.

**Changing a mod while the server runs.** `kiln reload <id>` (or a `reload <id>` line in `kiln/control/<name>.cmd`) loads
a Kiln mod's new version without a restart: its code, data packs, `blocks/` and `quests/` files apply again. Some parts
only change at the next start, and the reload says so (since 0.2.0-dev.31.17):
- refused, with the reason first: `RestartRequiredBoot: ...` for a mod with boot content (`"boot"` in its
  `kiln.mod.json`, or in its new version's: the running version stays loaded), `RestartRequired: <id> is a native
  mod ...` for a mod in `kiln/native/`, and `RestartRequired: mod <id>'s new version changes "side" ...` for a new
  version with another `"side"` (the running version stays loaded; a mod's side holds until the next start);
- applied, with what waits named in the reply: `reloaded <id> 1.2.0; registry: 2 edits need a restart: <id>
  balance.levelCap, ...`. Registry edits of values the game reads only at start (the balance table, and fields no mod
  changed at the start) keep the start's value until you restart;
- `kilnctl status <instance>` shows it too: `registry  2 registry edits wait for a restart: ...` (or `no registry edit
  waits for a restart`).

The full list, key by key: [architecture.md](architecture.md#what-reload-id-covers).

**EML mods on a server that runs ShroudForge.** EML mods go into `mods/<mod>/` (the folder with the mod's `mod.json`).
Without a profile, Kiln hosts ShroudForge on a server when `mods/` holds a switched-on ShroudForge mod, or when
ShroudForge ran there before (its `shroudforge/state.json` records prepared asset mods). ShroudForge then runs the EML
mods instead of Kiln, and it runs one only while the mod's `extended.mod.json` says `"enabled": true`. An EML mod you
unzip yourself has no such file, so ShroudForge keeps it off, and a server has no in-game menu to switch it on. Put this
file into each EML mod's folder as `extended.mod.json` (a mod that already has one: set its `"enabled"` to `true`):

```json
{"schemaVersion":1,"launcher":"EML","enabled":true,"targets":["client","server"],"settings":{}}
```

Restart the server. Since 0.2.0-dev.30.3, `kiln/logs/kiln.log` warns at the start when ShroudForge has EML mods off
(`kiln-eml: 2 EML package(s) in … are switched off in ShroudForge or refused by it, so nothing runs them (…)`), and
`kiln/state/eml.json` lists each one as `off-in-shroudforge` with what to do. In such a start EML mods in
`kiln/eml/mods` do not run either (ShroudForge reads only its own folder): move them to `mods/`. Without ShroudForge,
Kiln runs the EML mods in `mods/` and `kiln/eml/mods` itself; the file does no harm there.

**Mods with a cook recipe** (`assets/cook.json`: player animations, models, sounds) are made from the game's files on each
machine; a mod archive doesn't carry them. A mod with player animation states needs its cooked clips on the server too:
without them the server refuses those states, and then refuses every player whose game has them. Cook it on the server:

```
kiln cook <server folder>/kiln/mods/<mod> --game <server folder>
```

A packaged mod is cooked the same way, `kiln cook <server folder>/kiln/mods/<id>.kiln --game <server folder>`: the
package is only read, and its cooked files go where the server's Kiln reads the package's files from
(`kiln/data/<id>/.kiln-content/<sha256>/assets/cooked`). Cook it again after replacing the `.kiln` with an update. Stop the
server first: a cook of a package is refused while that server runs (its folder is unpacked again when it is not there as the
package holds it, under the server that reads it).

`kiln` is the command line tool in a release's `sdk/` folder (`kiln` for Linux, `kiln.exe` for Windows). It carries the
cook tools itself and unpacks them on first use into Kiln's data folder (`cooktools/`): no Kiln source is needed. What it
needs from the machine is Python 3.10 or newer (`python3`). Python 3.14 reads the game's archives by itself; an older
one uses the system's zstd library (libzstd, which nearly every Linux has) or the `zstandard` package, and `kiln cook`
says in one sentence what is missing. On Windows, set `KILN_PYTHON` to a `python.exe`, or cook with the launcher, which
brings its own Python. So this works on your own server, not on a rented one with only FTP. A developer's checkout
still wins when `KILN_REPO` names one. The cook makes what the server uses
(animations, skeletons, graphs, templates) and skips what only a player's game draws (models), one line each:
`step 5 model moves_blade_anim: skipped on a dedicated server: only a game client draws it`. Cook again after every game
update.

**What the server's own cook made, and what it did not.** The cook records what it wrote in the server's
`kiln/state/cook-receipts`, and Kiln compares every cooked file it loads with those receipts
([modding/cooking.md](modding/cooking.md)). A cooked file no receipt lists (copied from your PC, from a download, or
cooked by Kiln 0.2.0-dev.26 or older) is loaded with a warning by default (`… cooked files loaded that were not cooked
on this machine …`); with `"cooked": "local"` in `kiln/kiln.json` it is not loaded. You do not have to do anything after
updating Kiln: the server keeps running as before. You should run the `kiln cook` line above once more for each mod with
a recipe all the same: it writes the receipts for what is there (it cooks each recipe that has none), the warnings go,
and the default may change to `"local"` in a later release, which does not load cooked files without one. `"cooked": "any"` loads every cooked file without a
word (development servers).

**A cooked mod is the same mod on the server and in a player's game.** Everything the cook makes from the game goes into
the mod's `assets/cooked` folder, and that folder does not count as the mod: the hash the server advertises for the mod,
the hash a modpack names and the one a player's game compares all leave it out (the mod's identity,
[launcher/contracts.md](launcher/contracts.md) 5.11). Nothing else in the mod's folder changes: the server reads the
shipped `assets/assets.json` as it is and skips a model's entries by what they are, with one line in `kiln/logs/kiln.log`:
`assets: …/kiln/mods/<mod>: icons 0 (4 entries for clients only, skipped on this server), …`. So the launcher no longer
lists a cooked mod as missing or changed after a join, and a modpack built from the server's folder (which leaves
`assets/cooked` out) is the mod your players have, cooked or not.

Cooked with 0.2.0-dev.26? That version's cook wrote `"side": "client"` on the models' entries of the server's
`assets/assets.json`, which made the server's copy another file than the players'. The server notes it at its start
(`… model entries in assets/assets.json carry a "side": "client" mark …`). Run the same `kiln cook` command again: it sees
the old cook's report in `assets/cooked`, cooks again and takes the marks out, and nothing else of the file changes.
When the mod's manifest was written by the cook itself (as `kiln build` does), the file is then the shipped one again,
byte for byte. If its author formatted it by hand, the old cook already rewrote the whole file: copy the mod's own
`assets/assets.json` over it (or install the mod again) and cook once more. The cook takes a mark out only with that
old report as its evidence: without it (the `assets/cooked` folder was deleted, or the mod itself ships the mark) the
mark stays, the cook says so, and putting the mod's own `assets/assets.json` back is the way. Build the server's modpack again afterwards: a pack built by dev.26
from a cooked folder carries the cooked files and the old hash, and the launcher refuses it.

No Python on the server? Cook the mod on a PC with the game, then copy the mod folder with its `assets/cooked` folder to
the server. That works when the PC's game and the server run the same Enshrouded update (after a game update, update
both, then cook again; `game.version` in `assets/cooked/cook-report.json` names the build a cook read). The cooked
animations are byte for byte the same from either side's files. The copied folder also holds the models; the server skips
them like the ones it did not cook.

What players need depends on the mod. Its `kiln.mod.json` says it in `clients`:

| `clients` | Players need | Players without it |
|---|---|---|
| `none` | nothing: plain Enshrouded works | join normally |
| `kiln` | Kiln; the server sends them the mod's new items and definitions | can't join without Kiln |
| `mod` | Kiln and the mod itself | refused, with a message naming the mod |

When a mod leaves `clients` out, Kiln guesses it from the mod's `side` (a server-only mod: `none`, others: `mod`),
but by default only a value the mod states makes the server turn players away. The joining rules can be changed in
`kiln/config/network.json` (`modSync`); see [network.md](network.md). `modSync: off` also waives the join checks that
compare what each side built from the same mods (the player animation graph, and NPCs with a body of their own,
`kiln.npcbodies`): such a player joins, and the server only logs a warning. A player whose game lacks a body the server
spawns may then crash when that NPC reaches them: the game crashes on an entity of a template it doesn't have (see
[network.md](network.md#clients-without-kiln)). Keep it on for servers with authored NPC bodies.

**Modpacks.** Players get `mod` mods from your server's modpack: you build it in the Kiln Launcher (Servers > your
server > Modpack), upload the zip anywhere players can download over https, and enter the link. Kiln then offers it
to every player who is refused for a missing mod, and the player's launcher installs it after they agree. The
launcher builds the modpack from the server's own mod folders, so it needs the server on the same PC or over SSH; on a
rented host that means working from a copy of the server folder, which we haven't tested. Details:
[launcher/modpacks.md](launcher/modpacks.md).

## Kiln's server settings (`kiln/config`)

Kiln's own settings are JSON files in `kiln/config` (or the active profile's configDir). Each is optional: without it,
or without a key, the default applies.

| File | Sets | Details |
|---|---|---|
| `permissions.json` | permission groups and rules for players and the server's user groups (who may use what) | [permissions.md](permissions.md) |
| `network.json` | the joining rules: `modSync`, `versionMatch`, `requireKiln`, ... | [network.md](network.md) |
| `chat.json` | `unknownCommands`: what a command no mod knows gets | [services/chat.md](services/chat.md) |
| `characters.json` | `importProgress`, `storage`: whether the server takes the progress and storage a character brings | [services/character-data.md](services/character-data.md) |
| `combat.json` | `meleeSampling: false` turns melee hit sampling off (read at start) | [services/combat.md](services/combat.md) |
| `build.json` | `fixBaseWaterSave` (default `true`): with Kiln's save regions on (`build.persist`), base water saved from then on comes back where it was after a restart (water a base edge cuts in half may still be lost); `false` leaves the game's own save, which moves it half a metre at each restart (read at start, since 0.2.0-dev.32.17) | [services/build.md](services/build.md#water-since-020-dev3217) |

```json
{ "fixBaseWaterSave": false }
```

## Game updates

Every Enshrouded update changes the server program. Kiln checks the build at every start:

- **Kiln knows the build:** nothing to do.
- **Kiln doesn't know it yet:** under the default policy (`ask`) the server warns in the console and `kiln.log` and
  runs with mods (since 0.2.0-dev.32.6). With `"server": { "policy": "verified-only" }` in `kiln/kiln.json`, Kiln stays
  idle on an unverified build: no hooks, no managed mods, no native mods and no chained loaders (EML, EMF). A world
  loaded that way loses Kiln's content, so the start is backed up first (below). Either way a Kiln update with the
  new build's signatures usually follows. Then update Kiln (below).
- **Server build 27054986: keep it at 15 players.** A 16th player joining once a base exists can crash the server. This
  is the game's issue, not Kiln's.

### A start without Kiln's mods backs up the world first (0.2.0-dev.32.9)

A world that loads without Kiln's mods loses the blocks and items the mods added to it: the game has no template for
them, drops them as the world loads and makes that final when it saves, about 30 seconds later (a Flamebound Ledger and
its relays, a mod's chests and the items in them). So a server start that would load the world without Kiln's mods backs
up the world first. That is a start where:
- the build is not verified and the server's policy is `verified-only` (Kiln stays idle);
- Kiln is installed without the server's symbol definitions (`kiln/sigdb/server.json`; Kiln stays idle);
- the `kiln` folder is there but `dinput8.dll` or `kiln/kiln-core.dll` is not, and Kiln has records of a world (the
  game runs vanilla, for example after `kilnctl bundle uninstall`, which keeps the `kiln` folder).

The backup holds the savegame folder (`saveDirectory` in `enshrouded_server.json`) and Kiln's records of the server's
worlds (`kiln/data/worlds`, `kiln/data/worldtables/worlds`, `kiln/data/kiln.build/regions`, `kiln/data/kiln.terrain`),
each file with its checksum. It goes to `<backups>/<server>-before-mods-off/<UTC time>/`, beside the server's other
backups (kilnctl's `backup_dir`, `<server folder>.backups` by default; `<server>` is the kilnctl instance name or the
launcher's server id). The start's log says where, in the launcher's start messages or, for `kilnctl run`, in the
journal:

```
kilnctl: this start runs without Kiln's mods (a game version Kiln has not verified, with the policy verified-only: Kiln stays idle), and a world loaded so loses the blocks and items mods added to it at its next save: the save and Kiln's world records are backed up first, 42 files (18.2 MB) in /srv/enshrouded/myserver.backups/myserver-before-mods-off/20261201T221500Z
```

- **How many:** 10 per server. One of them is never deleted: the first backup since the server last started with
  Kiln's mods. That one was made before the world was saved without them; the later ones already hold the damage.
  Delete it yourself when you no longer need it. The other 9 are the newest. A start that finds the save and Kiln's
  records byte for byte as in the newest of these (a restart loop, a crash before the world saved) makes no new copy and
  says so, so a restart loop pushes no older backup out.
- **If the backup fails** (a full disk, a folder it cannot write), the server does not start. The log line says why,
  names the backup folder and the ways out. `kilnctl run` then exits 1, which kilnctl's systemd unit does not restart.
  Then either make room on that disk (or set `backup_dir` in the kilnctl instance file to a folder on another disk), or
  make the start load Kiln's mods: a Kiln update that knows the game version or the server's policy back to `ask`, or
  install Kiln again when its files are missing. Then start the server again. A server whose disk is full could not
  write its save either. If only deleting the old backups failed, the server starts and the line says so.
- **Which starts:** a start from the Kiln Launcher, `kilnctl run` (so `kilnctl start` and the systemd unit),
  `kilnctl supervise`, and the restarts they make. A server started another way (a rented host's panel, the exe run
  directly) makes no backup.

**To restore** one, with the server stopped: in the Kiln Launcher, open the server's Backups page and press Restore on
the backup marked "before mods off" (named `before-mods-off-<UTC time>`). The launcher checks every file first, backs up
what it is about to replace into the same folder (listed as `before-restore-<UTC time>`), then puts the files back all
together or not at all. Files the backup does not have stay
where they are. While a backup or a restore of that folder runs, a start of the server (a systemd restart too) is
refused with a line that says so, and a restore that finds the server running again is refused. By hand: stop the server, copy the backup's `savegame/` into the savegame folder and its `kiln-worlds/`,
`kiln-worldtables/`, `kiln-build-regions/` and `kiln-terrain/` into `kiln/data/worlds/`, `kiln/data/worldtables/worlds/`,
`kiln/data/kiln.build/regions/` and `kiln/data/kiln.terrain/`, replacing the files there. Then start the server once
Kiln's mods load again (a Kiln update that verifies the build, or the policy back to `ask`), or the world loses them
again.

### A new game version's first start backs up the world first (0.2.0-dev.32.14)

The first time the server starts a build Kiln has no verified record of (a game update Kiln does not know yet), Kiln
itself copies the world before anything of Kiln's or of a mod touches the game: under policy `ask` (the default, where
Kiln warns and continues with its mods), `any` and `verified-only` alike, and whoever started the server (the launcher,
`kilnctl`, a rented host's panel, the exe run directly). Kiln's mods on an unknown build are where a save can go wrong (a
field that moved in the update), so this copy is from before the first such session.

- **What:** the savegame folder (`saveDirectory` in `enshrouded_server.json`, all of it) and Kiln's records of the
  server's worlds (`kiln/data/worlds`, `kiln/data/worldtables/worlds`, `kiln/data/kiln.build/regions`,
  `kiln/data/kiln.terrain`), each file with its checksum. The originals are only read: nothing is moved, changed or deleted.
- **Where:** in the server folder, `kiln/backups/new-build/<UTC time>-<build>/` (the format of the backups above). The
  server's log (`kiln/logs/kiln.log`) says where, in a line starting `save backup:`:

```
save backup: the first start of game build 1a2b3c4d5e6f (Kiln has no verified record of it): copied 42 files (18.2 MiB) of the saves and Kiln's world records to Z:\srv\enshrouded\kiln\backups\new-build\20261204T120000Z-1a2b3c4d5e6f before any hook; the launcher's Backups list has it ("before a new game version")
```

- **When:** once per server build (`kiln/backups/new-build/builds/<exe sha256>.json` marks it; delete that file to back
  up the build again at its next start).
- **How many and how big** (`kiln.json` `"new_build_backup"`, also in the `"server"` section): the newest 3 (`"keep"`,
  1 to 50) are kept; a copy bigger than 4096 MiB (`"max_mib"`) is not made, and none is made unless 2 GiB stay free on
  that disk afterwards (the server's own saves need room). The log line says which, as a warning; not enough room tries
  again at the next start, too big does not (back the world up yourself, or raise `max_mib` and delete the build's marker).
  `"enabled": false` turns it off.
- **If it fails** (a file it cannot read, a full disk), the log line says why as an error, `kiln/state/boot.json` lists
  it among its errors, and the server starts all the same: a Kiln that stayed idle would load the world without its
  mods, which loses their blocks and items. The next start tries again. On Windows a start while the launcher restores one
  of these backups copies nothing either (the restore holds `kiln/backups/new-build/.lock`; a server under Wine does not
  see the Linux launcher's lock), and the next start backs up.

**To restore** one, with the server stopped: in the Kiln Launcher, the server's Backups page lists it as "before a new
game version" (named `new-build-<UTC time>-<build>`); Restore checks every file, backs up what it is about to replace into
the same folder (listed as `new-build-before-restore-<UTC time>`), then puts the files back all together or not at all.
By hand: stop the server and copy the backup's `savegame/` into the savegame folder and its `kiln-worlds/`,
`kiln-worldtables/`, `kiln-build-regions/` and `kiln-terrain/` into the four `kiln/data` folders, replacing the files there.

Players' games are separate: their Kiln needs to know their game build too. Players with the launcher get that from
Kiln updates in the launcher.

On Linux, `kilnctl update myserver` stops the server, backs up the save, updates the game through SteamCMD, says
whether Kiln knows the new build, and starts the server again. Teaching Kiln a new build itself needs a Kiln source
checkout; without one, wait for the Kiln update like everyone else.

## Updating Kiln

With the server pack:
1. Stop the server.
2. Delete `kiln/dotnet`, `kiln/host`, `kiln/services` and `kiln/sigdb`. They are Kiln's own files; your mods,
   settings and data live in other folders.
3. Upload or unzip the new pack the same way, replacing `dinput8.dll` and the files in `kiln/`.
   Edited `kiln/kiln.json`? Don't overwrite it, or make your change again after.
4. Start the server and check `kiln/logs/kiln.log`.

With kilnctl: `kilnctl stop myserver`, `kilnctl deploy myserver --bundle kiln-runtime-<new version>.zip`, `kilnctl
start myserver`. kilnctl removes files the new version no longer has, keeps your `kiln/kiln.json`, and backs up
anything it overwrites.

### Staged updates (0.2.0-dev.30.9)

An admin tool can also stage a mod or Kiln update while the server is running. Kilnwarden does this through
Kiln.Admin. The update is applied at the next start, before anything loads it:
- **Kiln** is applied by `dinput8.dll` before it loads `kiln/kiln-core.dll`.
- **Mods** (`kiln/mods/<folder>`) are applied by Kiln before it reads any mod.

Checksums are checked when the update is applied. A crash or a power cut leaves either the old version or the new one,
never a mix. The replaced version is kept in `kiln/staged/previous/`, so a rollback can be requested for the next
start. Kiln also rolls back on its own, once:
- a mod that fails to load right after its update;
- a Kiln update whose first start doesn't reach the point where the mods load.

After you update Kiln with kilnctl or the launcher, the version a staged update kept can no longer be rolled back:
the kept files and the new install would mix. `kiln.log` says what happened in lines that start with `staged:`. A start that stops before the mods load (a crash, or
a stop within the first seconds) counts as a failed start after a Kiln update. Your mods' data (`kiln/data`) and
settings (`kiln/config`) are never touched. Details: [staged-updates.md](staged-updates.md).

Restart the server to apply what is staged. To get rid of a staged update without an admin tool, delete its folder:
`kiln/staged/mods/<folder>/` or `kiln/staged/kiln/`. To ask for a rollback by hand (for example when the server no
longer starts), stop the server, create `kiln/staged/rollback/kiln.json` or `kiln/staged/rollback/mod.<folder>.json`
with the content `{}`, and start it again.

## Removing Kiln

With the server pack:
1. Stop the server.
2. Delete `dinput8.dll` and the `kiln` folder.
   To keep your mods' saved data, copy `kiln/data` (and `kiln/config` for their settings) somewhere first.
3. Start the server. It runs vanilla. Your savegame isn't touched.

With kilnctl: `kilnctl bundle uninstall --dir ~/srv/enshrouded/myserver`. It removes Kiln's files and puts back
whatever it replaced, byte for byte (another loader's `dinput8.dll` too). The `kiln` folder stays with your mods,
settings, data and logs; delete it if you don't need them.

## What hasn't been tested

- A real Windows PC: the server side ran under Wine only.
- Rented hosts, by us: players report that GTXGaming and G-Portal work and Nitrado doesn't (it blocks custom DLLs; see
  [Rented server](#rented-server)); other hosts are untried. Hosts that run Windows servers under Wine need the
  `WINEDLLOVERRIDES` setting from the host.
- A modpack built for a rented server from a local copy of its folder.

For developers: the pack is built by `tools/release/lib/serverpack.py` during a release
([releasing.md](launcher/releasing.md)).
