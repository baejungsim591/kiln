# Server modpacks

Crucible packs (format 2, `.kilnpack`, made by players for players) are another thing: [crucible.md](crucible.md).

How a player gets a server's mods: the server says what it needs, the launcher offers it, the player agrees, the
launcher downloads, checks and installs it into a profile. Formats: [contracts.md](contracts.md) 5.8 and 5.9,
`schema/kiln-modpack.schema.json`, `schema/state-last-server.schema.json`. Handshake side: [../network.md](../network.md)
"Server modpacks". Code: `crates/kiln-manage/src/modpack.rs`, `launcher/src-tauri/src/commands/{server,modpack}.rs`,
`launcher/src/pages/servers/{ServerModpackPage,ModpackOffer}.tsx`.

## Server admin: build and publish (`/servers/:id/modpack`)
1. **What players need**: the server's mods with `clients: "mod"` (the same rule as Kiln.Network's advertised list:
   `kiln/mods/*` and `kiln/native/*`, not `.disabled`, not failed), each with the kdh1 of its folder; a Kiln mod with
   its identity (contracts.md 5.11: what a cook left in `assets/cooked` does not count); another engine's mod with what
   stays the same while it runs (0.2.0-dev.29.18, [../engines.md](../engines.md)): the Library entry's kdh1 for the
   launcher's copy, else its files without logs and settings.
2. **Build** (`server_modpack_build(serverId, name, version)`, a task): a deterministic zip in
   `<data>/modpacks/built/<serverId>/<name>-<version>.zip`: `kiln-modpack.json` first, then `<kind>/<id>/...` sorted
   bytewise, one fixed time (the newest file's), mode 0644, deflate level 6. The same mods give the same bytes and
   sha256. Dot entries are skipped and symlinks refused (kdh1's rules). A Kiln mod's cook outputs (`assets/cooked/`)
   are left out (dev.27): they are made from the server's game files and never shipped, and the mod's hash does not
   count them, so the pack's entry is the mod the server advertises and the one a player has after cooking it. A player
   who gets a mod with a cook recipe from a pack has to cook it (`kiln cook`) for its models and animations: the
   launcher does not cook yet. The manifest has the server's id and name (the
   id file is created in Kiln.Network's format if the server never ran), `kiln: ">=<the server's Kiln>"`, and each mod's
   kind, id, version, name, path, kdh1, clients, side. Another engine's mod is packed as the server runs it
   (0.2.0-dev.29.18): Kiln's copy with the files it placed and the owner's switch and settings in them (a ShroudForge
   mod's `extended.mod.json`, an EML mod's `config.txt`), never the files the mod wrote there, and a folder of the
   owner's own with every file but its logs (`*.log`). Its kdh1 is then often not what the server advertises (that leaves
   the settings out), so the mod also gets `identity`, the advertised hash. The build record goes to
   `<server>/kiln/data/kiln-network/modpack-build.json`.

   **Which launcher installs which pack.** A pack built by 0.2.0-dev.29.18 or later, and a pack built before it, both
   install with a player's launcher of 0.2.0-dev.29.18 or later. A player's older launcher compares `hash` alone. So it
   refuses a pack whose engine mod has an `identity`. It also refuses an older pack once the server runs
   0.2.0-dev.29.18 and advertises that mod by another hash (Kiln's copy, or a folder with settings files). It says "the
   modpack lacks what the server requires". The fix is the same for both: the player updates the Kiln launcher. The
   pack does not have to be built again for this.
3. **Publish** (`server_modpack_publish(serverId, url)`): the admin uploads the zip anywhere players can reach (https)
   and enters the URL. The launcher writes `modpack {url, sha256, name, version, size}` into `kiln/config/network.json`
   by editing only that value (comments and other keys stay) and asks a running server to re-read it (`network_reload`).
   From then on every REJECT and WELCOME carries the modpack.

## Player: the offer and the install
1. Kiln.Network writes `kiln/state/last-server.json` when a server answers the join. The launcher watches it
   (`kiln://last-server`); `modpack_pending(gameId)` returns it when Play should show it: every refusal (Play's refusal
   banner, with **Get modpack** only when the server advertises one), or a welcome that still lists missing mods from a
   server that advertises a modpack. Not when the user dismissed it (`modpack_dismiss`, kept in
   `<data>/modpacks/dismissed.json` per game and server): a dismissed modpack isn't offered again, a dismissed refusal
   without a modpack stays away until the next refusal.
2. **The consent modal** (`ModpackOffer`, opened from Play's refusal banner): server name and id, the refusal reason,
   the modpack's name, version, URL, size and sha256, what is missing (`modpack_inspect`, which downloads nothing),
   whether it holds native code, a "this runs code on your PC" warning, and a checkbox the user must tick. http URLs are
   refused unless Settings allow http modpacks.
3. **Install** (`modpack_install(gameId, {source: {url, sha256}, consent: true, allowHttp?, activate?})`, a task):
   - `consent` must be true (else `consent_required`; the Tauri command checks it again, and `allowHttp` needs the
     setting);
   - download with ureq (rustls) into `<data>/modpacks/downloads/<sha256>.zip`: https only unless allowed, at most 2 GB,
     the sha256 computed while streaming (mismatch: `hash_mismatch`, nothing kept), cancelable, progress in
     `kiln://task`; a cached download with the right sha256 is reused;
   - `verify`: the zip's sha256, `kiln-modpack.json` (format 1, ids, paths `<kind>/<id>` or `plugin/<file>.dll`, no
     duplicates), every entry inside a listed mod, no symlink entries, no absolute or `..` paths, each mod's kdh1
     recomputed from the zip's entries (a Kiln mod's identity). A Kiln mod with entries under `assets/cooked/` is
     refused (`refused`): no hash covers them. A pack built by 0.2.0-dev.26 or older from a cooked server folder is such
     a pack; the message says the server's operator has to build it again;
   - when last-server.json is about this server: every mod the server requires must be in the pack: a Kiln or native
     mod with the same hash; another engine's mod with the same hash or `identity`, or else in the same version
     (0.2.0-dev.29.18: the server's join never compares other engines' mods, and a pack built before 0.2.0-dev.29.18
     carries an older hash of the very same mod). Otherwise `hash_mismatch`. The message names the mods and says what to
     do, in order: update the Kiln launcher and try again; if the launcher is up to date, ask the server's owner to build
     the modpack again and publish it. A kind of mod the launcher does not know (a newer server's) says to update the
     launcher;
   - unpack into `<data>/modpacks/staging/<random>/`, kdh1 checked again on disk, `library::import`;
   - the profile bound to the server id (reused), else a new "Server: <name>", with exactly the pack's mods and
     `server {id, name, address, modpack}`;
   - unless `activate: false`: a save backup (reason `modpack`), then activation. The modal then offers Launch.

## A modpack zip dropped on the launcher
A drop anywhere on the window (`library_add`) never imports a zip with `kiln-modpack.json` at its root: it opens the
same consent (`ModpackDropOffer` in `launcher/src/shell/drop.tsx`): the file, the server and modpack it names, what is
new, native code, "This runs code on your PC" and a box to tick; then `modpack_install(gameId, {source: {path},
consent: true, activate: true})` (verify, import, the profile bound to its server, a save backup, activation), as above.
Dropping several modpack zips queues separate consent dialogs; each starts with an unticked box. Turning off
"Add new mods to the active profile" does not bypass this consent flow, including Library's drop target.

## A modpack dropped on a server's Mods page
(0.2.0-dev.32.3.) A modpack put onto a server brings server-side mods only. Dropping a Crucible pack (`.kilnpack`)
or a server's modpack (`.zip` with this format-1 `kiln-modpack.json`) on a server's Mods page, or picking one with Add
mods, installs the pack's **server-side mods** on that server and nothing else:
- a `.kilnpack` brings the mods its index does not mark unsupported on servers (`env.server`), optional ones as the
  pack has them by default; a format-1 modpack brings the mods it carries. Each then goes through the Add mods plan
  (where it goes, refusals: client-only manifests, EMF, XHL, other tools' packages), and the install only adds: the
  server's other mods stay;
- the dialog lists, per pack, what stays off the server and why: client-side mods (players install these with the
  pack), mods a server can't take (with the reason), mods not in the file, optional mods the pack has off;
- a pack file made for players warns that server-only mods are not in it: a pack downloaded from Crucible is put
  together for game clients, and a format-1 modpack only ever holds what players need. Get the server pack from its
  author, or make it in Pack Studio;
- not applied: the pack's game settings, its config overrides and its pack layer, and the players' modpack is not
  built (this page's Build). Pack Studio's publish to a server (`pack::install_server`, `kilnctl pack server`) still
  does all of that, and makes the launcher's mods on the server exactly the pack's: the others go into the launcher's
  backups with Undo, after an ask for a mod that changes skill costs (0.2.0-dev.32.25).
Details: [servers.md](servers.md) "mods", Add mods.

## Checks done
`cargo test -p kiln-manage --all-features --lib modpack`: deterministic build (two builds, same bytes), verify, a
tampered file (`hash_mismatch`) and an unlisted entry (`refused`), the required list against the manifest, extraction,
publish keeping comments, consent and https refusals, download with sha check and cleanup over a local http server.
Lab: the offline required list equals what the running server advertises (`lab_required_matches_server`).

Real client (build 1285601, a lab with `modSync: refuse`, net-test + netsample
required, the pack served by `python3 -m http.server --bind 127.0.0.1`): the first join was refused
(`refusing Alder ... net-test 0.1.0 (missing); netsample 1.0.0 (missing)`) and last-server.json said `rejected` with the
modpack and `missing [net-test, netsample]`; the launcher's refusal banner opened the consent modal; the install
downloaded the pack, imported `net-test/0.1.0+5fcff2b7` and `netsample/1.0.0+697edb89`, made the profile
"Server: Kiln lab mylab", backed up the saves and activated it; the next start booted the profile
(`mods: 2 loaded`, drop-ins off) and the rejoin got WELCOME (`Alder joined with Kiln 0.2.0-dev: 2 mod(s), 5 shared
channel(s)`; last-server.json `welcome`, `missing []`, the refusal in history).
