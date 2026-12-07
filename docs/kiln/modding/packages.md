# Shipping a mod as `.kiln`

A `.kiln` file is one read-only Kiln mod: a normal ZIP, with `kiln.mod.json` at its root. It works alongside folder
mods. Folder mods remain supported permanently and are still the default for the development/reload loop.

Use the SDK/runtime with package support (Kiln 0.2.0-dev.32.23, mod API 0.2.47) or newer when using `Context.Files`.
The SDK supplies the API requirement; `.kiln` adds no manifest field of its own.

This is a delivery format, not a new manifest or a trust badge. There is no package signing, signature requirement
or verified mark. Install only mods whose authors you trust: mod code runs in the game's process.

## Layout

```text
my-mod-1.2.3.kiln                 # ZIP, stored or deflate
  kiln.mod.json                 # unchanged manifest fields; no enclosing my-mod/ folder
  MyMod.dll
  MyMod.pdb
  MyMod.Dependency.dll
  icons/mod.png
  blocks/items.json
  blocks/generated/my-mod.json  # output of the SDK's build-time bake
  quests/generated/my-mod.json
```

The same mod-relative names work in a folder and in a package. Assemblies, sibling managed DLLs, symbols, icons and
content stay in the package; the runtime reads its contents without locking the file. Reloading reads the new bytes.
An unreadable or malformed package is reported, not silently installed as another format. Unsafe paths, duplicate
entry names, encrypted entries, overlapping entries and dishonest expanded sizes are refused. The archive's own
entry count and declared sizes provide the integrity bounds; there are no arbitrary mod-size or compression-ratio
caps on package installation.

`.kiln` is **not** `.kilnpack`. The latter is a Crucible modpack (`application/vnd.kiln.pack+zip`) and opens the
modpack preview. A `.kiln` is a single mod (`application/vnd.kiln.mod+zip`) and takes the normal mod-install path.
Renaming a modpack, native plugin or arbitrary ZIP to `.kiln` does not convert it into a Kiln mod: the root managed
manifest is required. Standalone data packs and native plugins retain their existing formats; managed mods can still
carry their usual JSON content and other assets.

## Build and distribute

```sh
kiln pack -c Release
# Equivalent SDK target
dotnet build -c Release -t:KilnPack
```

For managed mods both commands produce:

- `<id>-<version>.kiln`: the mod, ready to install or copy into `kiln/mods/`.
- `<id>-<version>.zip`: the release ZIP for Nexus during the transition. It contains only that `.kiln` file.

`KilnPackageOutputPath` chooses the output directory; a relative value is relative to the project, not the shell's
current directory. `kiln pack --json` returns `package` for the `.kiln` and keeps `zip` for the release ZIP.
Native projects still produce their existing folder-layout ZIP, not a `.kiln`.

KilnPack includes the output of the build-time bake, such as `blocks/generated/<id>.json`, after the build finishes.
Keep your source data folders included as usual (`KilnModFolders` / `CopyToOutputDirectory`). `KilnPackExclude` still
applies; its default leaves out `assets/cooked/**`. Those are game-derived outputs made on each player's machine, not
the SDK's portable definition bake. The launcher's cook (and `kiln cook <server>/kiln/mods/<id>.kiln --game <server>` on
a dedicated server) makes them for a package exactly as for a folder mod, never inside the `.kiln`: in the folder Kiln
unpacks the package into for the game's readers, `kiln/data/<id>/.kiln-content/<sha256>/assets/cooked` (the profile's
data folder when it has its own). Ship `assets/assets.json`, `assets/cook.json` and `blocks/*.materials.json` as your
own cook writes them: a package's cook cannot change its files, and one that would fails with a notice that says so. Do
not ship the player's config, state or caches inside your package.
`kiln publish --project` uses the release ZIP and audits the mod inside it as well.

## Develop and deploy

```sh
kiln deploy --reload                       # unchanged: copy a development folder
kiln deploy --package --server <folder>     # copy one <id>.kiln instead
kiln deploy --package --reload --server <folder>
# Equivalent SDK opt-in
dotnet build -t:KilnDeploy -p:KilnServer=<folder> -p:KilnDeployPackage=true
```

Package deployment replaces `<server>/kiln/mods/<id>.kiln`. It does not delete an existing development folder.
The new package is copied beside the old one and renamed over it, so a server that has the old one open keeps reading it
until it reloads, on Windows too. When it cannot be put in place the build stops with error `KILN013` and the old package
stays.
If a folder and a package declare the same mod id, **the folder wins**; the log and Mods page explain the conflict.
Move the development folder aside when you want to try its package. A package's filename need not equal its id:
identity still comes from `kiln.mod.json`.

## Install and update in the launcher

Double-click a `.kiln`, drag it onto the launcher, or use **Add mods** to pick it. It follows the normal mod-install
flow into the active profile (including the launcher's existing new-mod settings and profile picker when needed).
Its name, version and icon come from its manifest. Packages and folder mods appear together in Mods.
The Windows installer, the deb and the Linux AppImage (from its first start) give `.kiln` and `.kilnpack` files their
own icons and open them in the launcher on double-click, exactly as if dropped onto it (a `.kilnpack` goes to Crucible's
import); a program you chose yourself for these files stays your choice.

The Library preserves the original package bytes. It keeps a metadata copy of the manifest and display icons beside
them so the normal profile, version, icon and rollback tools work; this does not unpack the mod's code or content.
The game-side profile points to the `<id>.kiln` **file**, not the metadata folder. When the game can read the Library,
that path is the selected Library version's file. In Copy mode the launcher atomically replaces the single file
`kiln/profiles/<profile>/kiln/<id>.kiln`. Neither mode puts a profile-only selection in the shared drop-in folder.

The Library's `hash` still identifies its immutable storage (package bytes plus mirrored metadata). A package also
records `contentHash`, the logical `kdh1:` identity the runtime advertises and required-mod matching compares. It hashes
the files **inside** the package, not the ZIP bytes: skip paths with a dot-prefixed component and `assets/cooked/`,
NFC-normalize relative paths with `/`, sort by UTF-8 bytes, then SHA-256 the concatenated records
`path + "\0" + decimal-byte-length + "\0" + lowercase-SHA256-of-file + "\n"`; prefix the lowercase digest with `kdh1:`.
Compression, ZIP entry order and timestamps do not change that identity. Folder mods keep their existing identity.
Game-side profiles carry the logical hash; Library selections and Crucible storage references keep the storage hash.
Server modpacks carry both when needed and preserve the package when imported.

Manual installs, `kiln deploy --package` and standalone server sync use files directly in `kiln/mods/`; the tools
write `<id>.kiln`. To update a manual install, replace the old file rather than leaving two versions together.
Switching off a synced server package moves it to `kiln/disabled/kiln/`. As with folder mods, removing the mod
from the profile or server leaves its separate settings and saved data alone.

## Read files through `Context.Files`

`Context.Info.Directory` is not an unpacked asset directory for a packaged mod. Do not use it with `File`, `Directory`
or a path-only reader to reach your own JSON, icons or other resources. `Context.Files` provides read-only `Open`,
`ReadAllBytes`, `Exists` and `Enumerate` operations with package-relative paths, identically for folder mods.
Use `/` between path segments and keep paths inside the mod.

For example, a Shaper-style mod that reads `blocks/shaper-scaled.json` and its icon by filesystem path must migrate
both reads before shipping a `.kiln`:

Before (requires an unpacked mod folder):

```csharp
var scaledBytes = File.ReadAllBytes(Path.Combine(Context.Info.Directory, "blocks/shaper-scaled.json"));
var iconBytes = File.ReadAllBytes(Path.Combine(Context.Info.Directory, "icons/shaper.png"));
```

After (works in a folder or a `.kiln`):

```csharp
var scaledBytes = Context.Files.ReadAllBytes("blocks/shaper-scaled.json");
var iconBytes = Context.Files.ReadAllBytes("icons/shaper.png");
```

A streaming JSON read avoids making a separate byte array:

```csharp
using var input = Context.Files.Open("blocks/shaper-scaled.json");
using var scaled = System.Text.Json.JsonDocument.Parse(input);
```

Run `kiln lint` on your source project. [KL507](lint.md#kl507-package-file-path) warns about explicit own-folder
filesystem access and simple local path aliases. It is a source heuristic, not proof that every helper or dependency
is package-ready. Folder mods need no migration unless you choose to package them.

## Write outside the package

Packages are never written or used as writable directories. Keep settings in Kiln's config system
(`kiln/config/<id>…`) and state, runtime bakes and caches under `Context.DataDirectory` (`kiln/data/<id>/`, or the
profile's data root when configured):

```csharp
Directory.CreateDirectory(Context.DataDirectory);
File.WriteAllBytes(Path.Combine(Context.DataDirectory, "cache.json"), cacheBytes);
```

A package update leaves config and data alone. Do not put personal data inside a build output that you later pack.
For the manifest fields and dependency rules, see [manifest.md](manifest.md); for all SDK properties, see
[mdk.md](mdk.md), and for the command output, see [cli.md](cli.md).
