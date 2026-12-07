# The MDK: Kiln.Sdk, packages, templates

Four NuGet packages, built into a local feed by `KILN_OUT=… managed/Kiln.Sdk/pack.sh` (`$KILN_OUT/nuget`). They come with the
MDK, from that folder: they are not on nuget.org, and a project keeps it that way ([Package sources](#package-sources)).

| Package | Contents |
|---|---|
| `Kiln.Api` | `lib/net10.0/Kiln.Api.dll` (+ XML docs): what every mod compiles against. `kiln/lib/Kiln.<Service>.dll` and `Kiln.Testing.dll`: referenced only when a mod asks for them (`KilnServices`) |
| `Kiln.Sdk` | MSBuild SDK (`Sdk/Sdk.props`, `Sdk/Sdk.targets`, `Sdk/Kiln.Mod.targets`) and its task `tasks/net10.0/Kiln.Sdk.Tasks.dll`; the Roslyn analyzers and the game-id generator (`analyzers/dotnet/cs/`); the native SDK (`native/`) |
| `Kiln.Templates` | `dotnet new kiln-mod` and the other kinds in [Templates](#templates) |
| `Kiln.TestKit` | Mod tests under `dotnet test`, with no game ([unit-tests.md](unit-tests.md)) |

All four carry one version, a new one every pack. `managed/Kiln.Sdk/Sdk/Kiln.Version.props` holds the base (today 0.2.0; the mod API,
`Kiln.Mods.RuntimeApiVersion`, is 0.2.37 in 0.2.0-dev.32.9); `pack.sh` adds the rest:

| Built by | Version | Example |
|---|---|---|
| `tools/release/release.sh` (sets `KILN_SDK_VERSION`) | the release's | `0.2.0-dev.32.9` |
| `pack.sh` in a working tree | `<base>-dev.local.<yyyymmdd>.<hhmmss>` (UTC) | `0.2.0-dev.local.20261106.185929` |

NuGet keeps a package by id and version and never fetches that version again, so a package re-packed under the same
version would leave every project on the first one it restored (a `+build` suffix does not help: NuGet ignores it). The
packed Kiln.Sdk's own `Kiln.Version.props` and the packed templates' `kilnSdkVersion` default say the same version, so a
project made with `dotnet new` restores exactly the packages of that pack.

## A mod project
```xml
<Project Sdk="Kiln.Sdk/0.2.0-dev.32.9">
  <PropertyGroup>
    <KilnModId>my-mod</KilnModId>
    <Version>1.0.0</Version>
    <KilnServices>Players;Chat</KilnServices>
  </PropertyGroup>
  <ItemGroup>
    <KilnDependency Include="sample-lib" Version="^1.2" />
  </ItemGroup>
</Project>
```
Use the full version of the MDK pack you installed (for example `0.2.0-dev.32.9`), not the API base `0.2.0`.
The SDK sets `net10.0`, nullable, implicit usings, `EnableDynamicLoading`, no runtimeconfig/deps files; references
Kiln.Api and the listed services with `ExcludeAssets=runtime` (they come from `kiln/host` at run time and are never
copied); copies NuGet dependencies next to the mod (they load into the mod's own context).

### Properties and items
| Property | Default | Manifest field |
|---|---|---|
| `KilnModId` | lower-case `AssemblyName`, other characters → `-` | `id` |
| `KilnModName` | `AssemblyName` | `name` |
| `Version` | 1.0.0 | `version` |
| `Authors`, `Description`, `PackageLicenseExpression`, `PackageProjectUrl` | | `authors`, `description`, `license`, `url` |
| `KilnApiVersion` | the SDK's (0.2.37 in 0.2.0-dev.32.9) | `apiVersion` |
| `KilnSide` | server; `both` when `KilnServices` has `Blocks` | `side` |
| `KilnClients` | from the side: server `none`, otherwise `mod`; with `Blocks` in `KilnServices`, what the blocks need ([blocks.md](blocks.md)) | `clients`: what joining players need (`none`, `kiln`, `mod`; manifest.md) |
| `KilnEntryType` | | `entryType` |
| `KilnIcon` | | `icon`: a PNG path relative to the project folder, also its path in the mod folder; copied into the output. Without it a `mod-icon.png` beside the project file is copied and is the icon ([mod-icons.md](mod-icons.md)) |
| `KilnBoot` | | `boot`: `true` (the mod has boot content: its `Mod.OnBoot` runs before the game's first tick) or `required` (a failure of its boot content stops the start); empty or `false`: none |
| `KilnAdvanced` | false | `advanced` |
| `KilnFeatures`, `KilnExports` | | `features`, `exports` (`;` lists) |
| `KilnTestsAutoRun`, `KilnTestTimeoutSeconds` | | `tests` |
| `KilnServices` | | (references) Players, Chat, World, Items, Spawn, Time, Settings, … and `Testing`; `Stations` (since 0.2.0-dev.29.15) references Kiln.Blocks for `Stations` and `Bases` alone, without `Blocks`' side and clients defaults ([stations.md](../services/stations.md)). Names may be separated by `;`, `,`, spaces or line breaks; `Stations`, `Testing`, `Game` and `Blocks` are recognised in any case (since 0.2.0-dev.29.15) |
| `KilnServer` / `KilnModsDir` | | deploy target: a server folder / its `kiln/mods` |
| `KilnDeployPackage` | false | true: deploy one `<id>.kiln` instead of a development folder; leaves an existing folder alone (the folder wins) |
| `KilnReload` | false | KilnDeploy also writes `kiln/control/deploy-<id>.cmd` = `reload <id>` |
| `KilnPackageOutputPath` | next to the output folder | where KilnPack writes the `.kiln` and its release ZIP; a relative path is relative to the project folder, wherever the build runs from (since 0.2.0-dev.32.17; before, a build run from another folder wrote the zip there) |
| `KilnModFolders` | `content;assets;skills;quests;blocks;icons;impact;audio;vfx;models` | data folders copied into the mod folder |
| `KilnIncludeModFolders` | true | false: copy none of them automatically |
| `KilnPackExclude` | `assets/cooked/**` | globs KilnPack leaves out, relative to the mod folder. Cooked files are made from the player's own game, so they never ship |
| `KilnAnalyzers` | true | false: no KILN1xx analyzers ([analyzers.md](analyzers.md)) |
| `KilnGameIds` | `Items;Perks;Buffs;Skills;Workshops;Materials` | game-id constants generated from the local catalog; `All`, `None` ([catalogs.md](catalogs.md)) |
| `KilnBake`, `KilnBakeSteps` | true when `KilnServices` names Quests, Skills, Blocks or Vfx; 10 | bake what the code defines (quests, game-tree nodes, VFX, materials) into the mod, so the first start has it ([baked.md](baked.md)); false: no bake |
| `KilnCatalog`, `KilnCatalogSide` | `$KILN_CATALOG`, else `<data>/catalog`; server for `KilnSide` server, otherwise client | which catalog file `KilnGameIds` reads |

Items: `KilnDependency` (`Version`, `Optional`), `KilnLoadBefore`, `KilnLoadAfter`, `KilnIncompatible` (`Version`).

### Services and what they need
`KilnServices` lists the services your code uses. Some services expose types of others (`Kiln.Content` needs
`Kiln.Items`, for example). With the packages the SDK adds those references itself, so you list only what you call.
The dependency table comes with Kiln.Api (`kiln/lib/Kiln.Services.props`). KILN108 warns about a service your code uses
that is not listed.

### kiln.mod.json: generated or validated
Without a `kiln.mod.json` in the project folder, the build generates one from the properties. With one, the build
validates it and copies it. Either way the result is parsed by **the loader's own parser** (the task compiles
`managed/Kiln.Host/Manifest.cs`), so a manifest that builds is a manifest Kiln accepts. Errors: `KILN001` invalid
manifest (the message names the field), `KILN002` `entryAssembly` is not the built assembly, `KILN004` unknown
service in `KilnServices`; warning `KILN003` (unknown keys, short versions, id differs from `KilnModId`, a hand-written
`built` that is not this build's). Both output copies get `kilnBuild`, `gate` and (since 0.2.0-dev.32.17) `built`,
the newest artifact time of the assembly and the project's own `sigdb/client.json` and `sigdb/server.json` (omitted
without inputs). No-op builds keep it unchanged; the source manifest is not edited. Artifact dates do not declare
game compatibility and do not trigger launcher warnings ([manifest.md](manifest.md#built)).

A mod that changes characters or the world when players join says so with `joinEffects` (since 0.2.0-dev.32.27;
[manifest.md](manifest.md#joineffects)): the launcher's server asks show it before the mod goes onto a server. The
build does not generate it: there is no MSBuild property for it, so such a project keeps its own `kiln.mod.json`
(copied as written, the key validated by the loader's parser: an unreadable one is a `KILN003` warning, never an error).

### Targets
- `dotnet build`: the output folder **is** the mod folder (`<Mod>.dll`, `.pdb`, `kiln.mod.json`, NuGet dependencies).
  `KilnBake` runs the built mod under KilnHarness and writes what its code defines for the game's start into it
  ([baked.md](baked.md)); a mod that does not load without the game is not baked (a build line says so), other
  problems are a warning `KILN030`, never an error.
- `dotnet build -t:KilnDeploy -p:KilnServer=<server>`: copies the mod's files (not Kiln.*, not deps/runtimeconfig
  files) into `<server>/kiln/mods/<id>/`, replacing old dlls/pdbs. With `-p:KilnReload=true` the running server
  reloads it within a second (a mod that was not loaded yet is loaded: `reload` falls back to the folder).
- `dotnet build -t:KilnPack`: `<id>-<version>.kiln` (manifest at root, build-time bakes inside), plus a release ZIP
  containing only that package. Install the `.kiln` with the launcher or copy it into `kiln/mods`. See [packages.md](packages.md).
- `dotnet build -t:KilnDeploy -p:KilnServer=<server> -p:KilnDeployPackage=true`: deploy the package as `<id>.kiln`;
  the default `KilnDeploy` folder loop and `KilnReload` stay supported.

## Using the feed
```sh
KILN_OUT=<build dir> managed/Kiln.Sdk/pack.sh
dotnet new install $KILN_OUT/nuget/Kiln.Templates.<version>.nupkg      # the version pack.sh printed: the file, never the name
dotnet new kiln-mod -n MyMod --feed $KILN_OUT/nuget          # writes MyMod/nuget.config: the feed, nuget.org and the mapping below
```
Install the templates from the `.nupkg` file, as above (`kiln new` does). `dotnet new install Kiln.Templates` by name would also
ask nuget.org, where Kiln's packages are not published.

`dotnet new kiln-mod` options: `--modId`, `--services "Players;Chat"`, `--tests` (adds Kiln.Testing and a test
class, auto-run), `--feed <dir>`, `--server <dir>` (sets `KilnServer`). `kiln new` ([cli.md](cli.md)) does the same and
installs the templates when they are missing.
- A project names one Kiln.Sdk version (`<Project Sdk="Kiln.Sdk/<version>">`). To build it against a newer pack, change
  that version; the old packages in `~/.nuget/packages/kiln.*` can be deleted at any time.
- To keep experiments out of your user setup: `dotnet new … --debug:custom-hive <dir>`.

`dotnet new kiln-service -n Weather -o <repo>` (run at the Kiln repository root) creates a native + managed service
like `kiln.example`: `native/services/weather/`, `native/core/abi/services/kiln_weather.h`,
`managed/services/Kiln.Weather/`. The new assembly must be added to Kiln.Api's `InternalsVisibleTo` list.

### Package sources
`Kiln.Sdk`, `Kiln.Api`, `Kiln.TestKit` and `Kiln.Templates` are not on nuget.org. If a project's `nuget.config` lets NuGet
ask nuget.org for them too, anyone can publish a package under one of those names and your build could take it instead of
Kiln's. `Kiln.Sdk` is an MSBuild SDK: its code runs on your PC every time you build. The fix is a `nuget.config` that sends
every package whose id starts with `Kiln.` to the MDK folder and nowhere else (NuGet calls it a package source mapping):

```xml
<?xml version="1.0" encoding="utf-8"?>
<configuration>
  <packageSources>
    <clear />
    <add key="kiln-local" value="/path/to/the/MDK/nuget/folder" />
    <add key="nuget.org" value="https://api.nuget.org/v3/index.json" />
  </packageSources>
  <packageSourceMapping>
    <packageSource key="kiln-local">
      <package pattern="Kiln.*" />
    </packageSource>
    <packageSource key="nuget.org">
      <package pattern="*" />
    </packageSource>
  </packageSourceMapping>
</configuration>
```
- `<clear />` drops the sources from your user and machine NuGet settings, so only the two below it count.
- `kiln-local` is the folder that holds `Kiln.Sdk.<version>.nupkg`: the `sdk` folder of the MDK download, or
  `$KILN_OUT/nuget` after `pack.sh`. Everything that is not Kiln's (xunit, Newtonsoft.Json, ...) comes from nuget.org.
- Put the file next to the `.csproj`, or in a folder above it that holds your mods. NuGet reads the nearest one up the tree.
  If you reach nuget.org through a mirror, put its address in the `nuget.org` line. A private feed gets its own
  `<add>` and its own `<packageSource>` in the mapping; `Kiln.*` stays with `kiln-local`.
- **New projects have it.** Every template writes this file (since 0.2.0-dev.32.28), also without `--feed`: then `kiln-local`
  points at `PUT-THE-KILN-MDK-NUGET-FOLDER-HERE` and a restore fails, on purpose, instead of asking nuget.org:
  ```text
  error : Unable to find package Kiln.Sdk. No packages exist with this id in source(s): kiln-local. PackageSourceMapping is enabled, the following source(s) were not considered: nuget.org.
  error MSB4236: The SDK 'Kiln.Sdk/<version>' specified could not be found.
  ```
  (A `PackageReference` to `Kiln.Api` or `Kiln.TestKit` says `NU1101: Unable to find package Kiln.Api ...` the same way.) Put your
  MDK folder in `kiln-local`, or make the project again with `--feed <folder>`.
- **Older projects need the file added.** `kiln lint` and `kiln build` warn when a Kiln.Sdk project's nearest `nuget.config`
  is missing, has no `<clear />`, or does not send `Kiln.*` to a folder only: [KL801](lint.md#kl801-nuget-source-mapping),
  a warning, never an error. Copy the snippet above and set `kiln-local`.
- A project made before this change that already restored `Kiln.Sdk` from your MDK folder keeps working: the packages are
  in `~/.nuget/packages`. The file protects the next restore (a new version, a new PC, a cleaned cache).

## Templates
`--modId`, `--feed` and `--server` work on every mod template. `kiln new --list` shows all the options.

| Template | Gives you | Side, clients | Lab result |
|---|---|---|---|
| `kiln-mod` | A code mod; `--tests` adds `[KilnTest]`s | server, none | `tests: tpl-code: 2 passed, 0 failed` |
| `kiln-datapack` | `content/*.json` edits to game data | server, none | `Material_T1_Wood_Logs maxStackSize 1000 (game: 250)` |
| `kiln-items` | New items and recipes, `content/`, `icons/` | both, mod | `TplItems_Shard registered, TplItems_Blade registered`, `recipe TplItems_Blade_Recipe defined` |
| `kiln-creature` | A creature clone with level, scale and spawning | both, kiln | `TplCreature_Elite … registered: level 18, scale 1.3` |
| `kiln-body` | A creature of your own glTF: skinned body, animations, AI and an attack as blocks; the build cooks them | both, mod | `/<mod-id>` spawns one; `assets/cooked/cook-report.json` lists the skeleton, clips and graph; `cook-report.modelcook.json` lists the model |
| `kiln-spell` | A staff spell from building blocks, in C# and `blocks/*.json` | both, kiln | `spell frostshard -> 1 item(s), 1 recipe(s), 2 template(s), 1 program(s)` |
| `kiln-vfx` | An effect from nothing, in C# and `blocks/*.json`, a small PNG, keys to play it | both, mod | Builds, lints and cooks from a clean feed. How it looks is a manual check in a client |
| `kiln-ability` | An ability; `--impact` adds an Impact program | both, none | `ability tpl-ability:blast registered` |
| `kiln-quest` | A quest chain with its giver and conversation from building blocks, in C# and `blocks/*.json` | both, mod | `quest tpl-quest:road-work defined (Player, 1 steps, journal Native, owner tpl-quest)`, `quest tpl-quest:lost-crates defined (Player, 2 steps, …)` |
| `kiln-ui` | A game UI overlay (`--blocks true`: as blocks in `blocks/ui.json`, [ui-blocks.md](ui-blocks.md)) | client, mod | Correctly skipped by a server (`side` client). A client check is manual |
| `kiln-native` | A C++ mod, `CMakeLists.txt` + `native.json` ([native-mods.md](../native-mods.md); with kiln.world and kiln.abilities' headers, write `KilnWorldProgramInfo` / `KilnImpactProgramInfo`) | both | `native mod tpl-native 0.1.0 loaded (boot, … kiln_native_init ok)` |
| `kiln-model` | A glTF model with `assets/cook.json` | both, mod | `PASS TplModel_Blade.iconModel = …`, 3 references |
| `kiln-sound` | Sounds and cues, `audio/`, `assets/cook.json` | both, mod | `sound chime: … (new)`, `cue chime: … (new)` |
| `kiln-talents` | A talent tree, `skills/`, `icons/` | both, mod | `tree tpl-talents:talents registered (2 nodes…)` |
| `kiln-test` | A separate test mod; `--target <mod>` depends on it | server, none | `tests: tpl-test: 4 passed, 0 failed, 1 skipped` (the skip needs a joined player) |
| `kiln-service` | A native + managed service, run at the repository root | | Not part of this run |
| `kiln-item-blocks` | Items from blocks: a material, food, a sword, armor, a wand, a loot table and a recipe at a game station, in C# and `blocks/*.json` | both, kiln | See [below](#block-templates) |
| `kiln-world-blocks` | A crafting prop, a manual bench that needs it, an automated station, a container with starter loot and a lid, and a door with its swing and usable sides, in C# and `blocks/*.json` | both, mod | See [below](#block-templates) |
| `kiln-npc` | A friendly NPC on a game NPC's body: talk (`quests/talk.json`), wares, a roster entry; in data and C# | both, mod | Builds and lints. Talk and wares need a client |
| `kiln-creature-blocks` | A creature as data: a game body, a tuned AI, a behaviour with a rule, drops and spawns | both, kiln | Builds and lints |
| `kiln-cosmetic` | A hat, a hair style and a beard on the game's looks, in C# and `blocks/*.json` | both, kiln | Builds and lints. How it looks needs a client |
| `kiln-building-material` | A building material with a surface, and a terrain material, as data | both, mod | Builds and lints |
| `kiln-ability-blocks` | A weapon perk, an ability on a key, a talent tree and a trigger, in C# and `blocks/*.json` | both, mod | Builds and lints. Keys and the tree need a client |
| `kiln-unit-test` | An xunit project that runs a mod with no game, under `dotnet test` (Kiln.TestKit, [unit-tests.md](unit-tests.md)) | | Runs offline; not a lab mod |
| `kiln-events` | `[Subscribe]` methods, `Events.On` with a priority, and a cancelable event of the mod's own that other mods can change | server, none | Created from the packed SDK and built; not run in a lab |
| `kiln-saved-data` | A value for the world (`WorldData`) and one per player by Steam id (`PlayerData`), `/notes`, `/motto` | server, none | Created from the packed SDK and built; not run in a lab (the sample `SavedData` is tested offline) |
| `kiln-rules` | Kiln.Rules: a rule for everyone, a timed rule for one player (`/fly`), NoClip through Kiln's switch (`/ghost`) | server, none | Created from the packed SDK and built; not run in a lab |
| `kiln-network` | A network channel between the mod's server side and its client side: typed messages, a reply, a broadcast | both, mod | Created from the packed SDK and built; needs a client |
| `kiln-screen-effect` | Screen effects as blocks: a tint while a status lasts, a flash where a spell lands | both, kiln | Created from the packed SDK and built; what the screen shows needs a client |
| `kiln-hooks` | Advanced: a detour on a function of the game itself with Kiln.Hooks, which counts calls and runs the original (`KilnAdvanced`) | server, none | Created from the packed SDK and built; not run in a lab (the sample `HookSample` is) |
| `kiln-shader` | Advanced: a particle effect moved by the mod's own shader hooks (`shaders/swirl.hlsl`, the built `shaders/build/swirl.spv`, `blocks/vfx.json`) | both, mod | Created from the packed SDK and built, the built module arrives in the mod folder unchanged; what it draws needs a client |
| `kiln-system-wrap` | Your code around one of the game's own ECS programs: a typed wrap of `fuel_setup` (`Systems.Wrap<Ecs.Programs.FuelSetup>`, `AroundEach`) that makes wells refill faster, on the game's worker threads ([services/systems.md](../services/systems.md)) | server, none | Not yet created from the packed SDK; the same wrap is the sample `WaterWorks` (built in the tree) and the lab row "AroundEach fuel_setup scale x4" of `mods/tests/systems-test` |
| `kiln-world-program` | Advanced: a program of the mod's own in the game's scheduler (`kiln.programs.json` declares it, `EcsPrograms.Bind` gives it its code on the game's worker threads, the tick thread reads what it counted; `/census`) | server, none | Created from the packed SDK and built, `kiln.programs.json` arrives in the mod folder; run on a test server, where `/census` counted the world's entities with health |

### Block templates
The `-blocks` templates and `kiln-npc`, `kiln-cosmetic`, `kiln-building-material` build everything from typed blocks
([blocks.md](blocks.md)): no GUIDs, no game items to clone, and the build works out `clients` from the blocks. Start here.
`kiln-items` and `kiln-creature` stay for the advanced path: content-pack clones of game items and creatures, when you
need a field no block has yet.

```sh
dotnet new kiln-item-blocks -n MyItems --feed $KILN_OUT/nuget
cd MyItems && dotnet build && kiln lint .
```

Templates with C# block definitions also have `blocks/*.json` with the same kinds as data, under other names, so
you can keep the half you like. A lab load of `kiln-item-blocks` and `kiln-world-blocks` logs one `Blocks.Lowered` line per block
(results in WP-12's report for dev.20).
Crafting props written in C# enter the game's tables on the second start; the JSON versions work on the first.
`NeedsProps` is for a player's craft at a manual station. Automated stations reject it.
Container starter loot fills once per placed location. Lid movement, door direction and crafting menus need a client check.

Cooked files come from your own game: run `kiln cook` before the first build of `kiln-model`, `kiln-ability --impact`
and `kiln-sound`. `kiln build` does it when a recipe is out of date.

`dotnet new` gives items new GUIDs each time. If you delete a template project and create it again under the same name,
a world that saw the first one keeps its items as placeholders and logs `not registered in the server world: the name …
is a game item's` at every start. Your new items still register. Use a fresh world or another name to avoid it.

## Native mods
`Kiln.Sdk` carries a native SDK in `native/`, so a C++ mod builds without a Kiln checkout:

| In the package | What |
|---|---|
| `native/cmake/KilnPlugin.cmake` | `kiln_plugin(<name> <sources…> [NATIVE_JSON <file>] [OUTPUT_NAME <dll>])` and the `deploy` target |
| `native/cmake/clang-cl-xwin.cmake` | The Linux toolchain: clang-cl, lld-link and llvm-rc, with the MSVC CRT and Windows SDK from cargo-xwin |
| `native/include/` | `kiln_api.h`, `kiln_native.h`, `services/kiln_<name>.h`, and the C++ headers `kiln_hook.hpp` (`kiln::RawHook`, `kiln::MidHook2`; since 0.2.0-dev.29.17) and the other `.hpp` helpers (`kiln_blocks_json.hpp` and `kiln_boot_collector.hpp` also need nlohmann/json, which the package does not carry) |

```sh
kiln new native MyNative --server <server>
cd MyNative
kiln build && kiln deploy        # <server>/kiln/native/<id>/
kiln run --restart               # native mods load once per start
```
`kiln` finds the SDK in this order: `$KILN_SDK_DIR`, the restored package, the package in the feed (unpacked into
`<data>/sdk/`), the checkout's `managed/Kiln.Sdk/native`. By hand, see the top of `CMakeLists.txt`, and unpack the package
without its timestamps (`unzip -DD`): NuGet stores UTC, so west of Greenwich the files look newer than the build and ninja
stops with `manifest 'build.ninja' still dirty`.
- On Linux you need `clang-cl`, `lld-link`, `llvm-rc`, `ninja`, and the Windows SDK (`cargo xwin env` once downloads it).
- On Windows use the Visual Studio generator, or Ninja from a developer prompt, with no toolchain file.

Without `NATIVE_JSON`, `kiln_plugin` builds a Kiln plugin for `kiln/plugins/`. The contract is in
`docs/kiln/native-mods.md`.

## The tools around it
| Page | What |
|---|---|
| [cli.md](cli.md) | The `kiln` command: new, build, cook, deploy, run, reload, test, debug, lint, pack, logs, catalog |
| [analyzers.md](analyzers.md) | KILN1xx: what the compiler tells you about threads, hot reload and the manifest |
| [catalogs.md](catalogs.md) | The local game-data catalog and the game-id constants |
| [debugging.md](debugging.md) | Breakpoints in a running server with `kiln debug` |
| [vscode.md](vscode.md) | The VS Code extension |

## Inside the Kiln repository
In-tree mods use the same SDK without NuGet: import the files directly and the SDK switches to project references
(Kiln.Api, `managed/services/Kiln.<Service>`, Kiln.Testing, and Kiln.Sdk itself for its task, which runs out of
process from `$KILN_OUT/sdk-tasks/`):
```xml
<Project>
  <Import Project="../../../managed/Kiln.Sdk/Sdk/Sdk.props" />
  <PropertyGroup> … </PropertyGroup>
  <Import Project="../../../managed/Kiln.Sdk/Sdk/Sdk.targets" />
</Project>
```
`mods/samples/build.sh` builds the samples this way and lands them in `$KILN_OUT/mods/<id>` with `KilnDeploy`
(`-p:KilnModsDir=$KILN_OUT/mods`); `tools/deploy-server.sh <server> --loader-samples` does that and deploys them.
`tools/deploy-server.sh` ships every folder with a `kiln.mod.json` under `$KILN_OUT/mods`: the mod's own files, plus
its entry assembly and `exports` even when they are named `Kiln.*`.
