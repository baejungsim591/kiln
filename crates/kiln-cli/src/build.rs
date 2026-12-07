// SPDX-License-Identifier: MIT
//! `kiln build | cook | deploy | pack`: Kiln.Sdk's MSBuild targets for C# mods, CMake + kiln_plugin for native mods,
//! the repository's cook tools for recipes.

use crate::out::{self, CliError};
use crate::project::{Kind, Project};
use crate::{server, tools};
use anyhow::Result;
use serde_json::{Value, json};
use std::path::{Path, PathBuf};
use std::process::Command;

#[derive(clap::Args)]
pub struct BuildArgs {
    /// A .csproj, a native mod folder, or a folder holding one (default: the current folder).
    pub project: Option<PathBuf>,
    /// Debug (default) or Release.
    #[arg(short = 'c', long = "configuration")]
    pub config: Option<String>,
    /// Do not run `kiln cook` first.
    #[arg(long)]
    pub no_cook: bool,
    /// Extra arguments for dotnet build / cmake --build (after --).
    #[arg(last = true)]
    pub extra: Vec<String>,
}

#[derive(clap::Args)]
pub struct CookArgs {
    /// The project, or an installed mod's folder (with its kiln.mod.json), or an installed .kiln (cooked in the folder
    /// the game's Kiln unpacks it into, `kiln/data/<id>/.kiln-content/<sha256>`, which --check does not make; one that
    /// ships its own assets/cooked is left as it is); default: the current folder.
    pub project: Option<PathBuf>,
    /// Only say whether a cook is needed (exit 1 when it is); never reads the game.
    #[arg(long)]
    pub check: bool,
    /// Cook every recipe, also one whose own check calls it up to date. That check reads the mod's files only: use
    /// this after the game (or the dedicated server) was updated, since cooked files are made from the game's data.
    #[arg(long, conflicts_with = "check")]
    pub force: bool,
    /// The game folder the tools read (default: $KILN_GAME, else the installed client). A dedicated server's folder
    /// cooks what a server uses and skips the models, which only a game client draws.
    #[arg(long)]
    pub game: Option<PathBuf>,
}

#[derive(clap::Args)]
pub struct DeployArgs {
    pub project: Option<PathBuf>,
    /// Server or game folder with Kiln, a lab name, or a server instance id.
    #[arg(long)]
    pub server: Option<String>,
    /// Hot-reload the mod in the running server afterwards (C# mods; native mods load once per start).
    #[arg(long, short = 'r')]
    pub reload: bool,
    /// Deploy a read-only .kiln instead of the default development folder (managed mods only).
    #[arg(long)]
    pub package: bool,
    #[arg(short = 'c', long = "configuration")]
    pub config: Option<String>,
    #[arg(last = true)]
    pub extra: Vec<String>,
}

#[derive(clap::Args)]
pub struct PackArgs {
    pub project: Option<PathBuf>,
    #[arg(short = 'c', long = "configuration")]
    pub config: Option<String>,
    /// Where to write the zip (KilnPackageOutputPath).
    #[arg(long, short = 'o')]
    pub output: Option<PathBuf>,
}

fn config_args(c: &Option<String>) -> Vec<String> {
    c.iter().flat_map(|c| ["-c".to_string(), c.clone()]).collect()
}

/// KL801 (docs/kiln/modding/lint.md): the project restores Kiln packages (Kiln.Sdk, Kiln.Api, Kiln.TestKit), and its nearest
/// nuget.config is missing, has no `<clear />`, or does not send `Kiln.*` to a local folder only. A warning, never a stop:
/// the build runs as before. Printed to stderr, so `--json` keeps stdout as one document.
fn nuget_warning(p: &Project) -> Option<String> {
    nuget_warning_in(p, None)
}

/// [`nuget_warning`], looking for the nuget.config no higher than `stop` (tests).
fn nuget_warning_in(p: &Project, stop: Option<&Path>) -> Option<String> {
    if p.kind != Kind::Dotnet || !std::fs::read_to_string(&p.path).is_ok_and(|t| kiln_manage::lint::nuget::references_kiln_packages(&t)) {
        return None;
    }
    Some(kiln_manage::lint::nuget::check_in(&p.dir, stop)?.message())
}

pub fn build(a: BuildArgs, json: bool) -> Result<i32> {
    let p = Project::find(a.project.as_deref())?;
    let warning = nuget_warning(&p);
    if let Some(w) = &warning {
        eprintln!("kiln: warning KL801: {w}");
    }
    if !a.no_cook {
        cook_project(&p, false, false, None, json, true)?;
    }
    let ok = match p.kind {
        Kind::Dotnet => {
            let mut cmd = Command::new("dotnet");
            cmd.arg("build").arg(&p.path).arg("-nologo").args(config_args(&a.config)).args(&a.extra);
            tools::run_passthrough(&mut cmd, json)?.success()
        }
        Kind::Native => native_build(&p, a.config.as_deref(), None, &a.extra, json)?,
    };
    if json {
        let mut doc = json!({"ok": ok, "project": p.path, "kind": kind_name(p.kind)});
        if let Some(w) = warning {
            doc["warnings"] = json!([{"code": "KL801", "rule": "nuget-source-mapping", "message": w}]);
        }
        out::print_json(&doc);
    }
    Ok(if ok { 0 } else { 1 })
}

fn kind_name(k: Kind) -> &'static str {
    match k {
        Kind::Dotnet => "dotnet",
        Kind::Native => "native",
    }
}

pub fn deploy(a: DeployArgs, json: bool) -> Result<i32> {
    let p = Project::find(a.project.as_deref())?;
    if a.package && p.kind == Kind::Native {
        return Err(CliError::usage("--package is for managed mods; native mods deploy as folders").into());
    }
    let srv = server::resolve(a.server.as_deref(), Some(&p))?;
    if !srv.dir.join("kiln").is_dir() {
        return Err(CliError::new("not_found", format!("{} has no kiln/ folder: install Kiln there first", srv.dir.display())).into());
    }
    // a reload under an attached debugger leaves its breakpoints on the old copy (kiln reload refuses the same way)
    if a.reload {
        crate::control::refuse_while_attached(&srv.dir)?;
    }
    let (ok, id) = match p.kind {
        Kind::Dotnet => {
            let mut cmd = Command::new("dotnet");
            cmd.arg("build")
                .arg(&p.path)
                .arg("-nologo")
                .arg("-t:KilnDeploy")
                .arg(format!("-p:KilnServer={}", srv.dir.display()))
                .args(config_args(&a.config))
                .args(&a.extra);
            if a.package {
                cmd.arg("-p:KilnDeployPackage=true");
            }
            if a.reload {
                cmd.arg("-p:KilnReload=true");
            }
            let ok = tools::run_passthrough(&mut cmd, json)?.success();
            let id = if ok { p.property("KilnModId").ok() } else { None };
            (ok, id)
        }
        Kind::Native => {
            if a.reload {
                out::say(json, "note: native mods are never unloaded; the new DLL loads at the next start (kiln run --restart)");
            }
            let ok = native_build(&p, a.config.as_deref(), Some(&srv.dir), &a.extra, json)?;
            (ok, p.native_manifest().ok().and_then(|m| m["id"].as_str().map(str::to_string)))
        }
    };
    // The server loads a mod's cooked files only when a cook of that server made them (kiln.assets checks the receipts
    // in its kiln/state/cook-receipts): files cooked for another game are copied, never loaded there. Said once.
    if ok && !a.package && let Some(id) = &id {
        let deployed = srv.dir.join("kiln/mods").join(id);
        let cooked = deployed.join("assets/cooked");
        let made_here = kiln_manage::cook::check_receipts(&srv.dir, &deployed);
        if cooked.is_dir() && !(made_here.0 > 0 && made_here.1) {
            out::say(json, format!("kiln: {id}: its cooked files were made from another game; this one loads only what its own cook makes: \
                kiln cook {} --game {}", deployed.display(), srv.dir.display()));
        }
    }
    if json {
        out::print_json(&json!({"ok": ok, "project": p.path, "server": srv.dir, "via": srv.via, "id": id,
                                "package": a.package, "reload": a.reload && p.kind == Kind::Dotnet}));
    }
    Ok(if ok { 0 } else { 1 })
}

pub fn pack(a: PackArgs, json: bool) -> Result<i32> {
    let p = Project::find(a.project.as_deref())?;
    if p.kind == Kind::Native {
        return pack_native(&p, a.config.as_deref(), a.output.as_deref(), json);
    }
    let mut cmd = Command::new("dotnet");
    cmd.arg("build").arg(&p.path).arg("-nologo").arg("-t:KilnPack").args(config_args(&a.config));
    if let Some(o) = &a.output {
        let o = std::path::absolute(o).unwrap_or(o.clone());
        cmd.arg(format!("-p:KilnPackageOutputPath={}/", o.display()));
    }
    let ok = tools::run_passthrough(&mut cmd, json)?.success();
    let mut zip = Value::Null;
    let mut package = Value::Null;
    if ok {
        let props = p.properties(&["KilnModId", "Version", "KilnPackageOutputPath"], a.config.as_deref())?;
        let s = |k: &str| props.get(k).and_then(Value::as_str).unwrap_or("").to_string();
        let dir = a.output.clone().map(|o| std::path::absolute(&o).unwrap_or(o)).unwrap_or_else(|| PathBuf::from(s("KilnPackageOutputPath")));
        let dir = if dir.is_relative() { p.dir.join(dir) } else { dir };
        let f = dir.join(format!("{}-{}.zip", s("KilnModId"), s("Version")));
        if f.is_file() {
            zip = Value::String(f.display().to_string());
        }
        let f = f.with_extension("kiln");
        if f.is_file() {
            package = Value::String(f.display().to_string());
        }
    }
    if json {
        out::print_json(&json!({"ok": ok, "zip": zip, "package": package}));
    } else if let Some(p) = package.as_str() {
        println!("{p}");
    }
    Ok(if ok { 0 } else { 1 })
}

// ---- native (CMake) ----

fn native_build(p: &Project, config: Option<&str>, server: Option<&Path>, extra: &[String], json: bool) -> Result<bool> {
    tools::require("cmake", "CMake 3.24+ builds native mods")?;
    let sdk = tools::sdk_native_dir(None)?;
    let build = p.dir.join("build");
    let cfg = config.unwrap_or("Release");
    let mut conf = Command::new("cmake");
    conf.arg("-S").arg(&p.dir).arg("-B").arg(&build).arg(format!("-DKILN_SDK_DIR={}", sdk.display()));
    conf.arg(format!("-DCMAKE_BUILD_TYPE={cfg}"));
    if !cfg!(windows) {
        tools::require("clang-cl", "the Linux cross build uses clang-cl + lld-link and the xwin CRT/SDK (cargo xwin)")?;
        conf.arg(format!("-DCMAKE_TOOLCHAIN_FILE={}", sdk.join("cmake/clang-cl-xwin.cmake").display()));
        if kiln_manage::util::which("ninja").is_some() && !build.join("CMakeCache.txt").exists() {
            conf.arg("-G").arg("Ninja");
        }
    }
    if let Some(s) = server {
        conf.arg(format!("-DKILN_SERVER={}", s.display()));
    }
    if !tools::run_passthrough(&mut conf, json)?.success() {
        return Ok(false);
    }
    let mut b = Command::new("cmake");
    b.arg("--build").arg(&build).arg("--config").arg(cfg);
    if server.is_some() {
        b.arg("--target").arg("deploy");
    }
    if !extra.is_empty() {
        b.arg("--").args(extra);
    }
    Ok(tools::run_passthrough(&mut b, json)?.success())
}

fn pack_native(p: &Project, config: Option<&str>, output: Option<&Path>, json: bool) -> Result<i32> {
    if !native_build(p, config, None, &[], json)? {
        return Ok(1);
    }
    let m = p.native_manifest()?;
    let id = m["id"].as_str().unwrap_or("native-mod").to_string();
    let version = m["version"].as_str().unwrap_or("0.0.0").to_string();
    let stage = p.dir.join("build/mod");
    if !stage.join(&id).is_dir() {
        return Err(CliError::new("not_found", format!("{} was not staged by kiln_plugin(... NATIVE_JSON ...)", stage.join(&id).display())).into());
    }
    let dir = output.map(Path::to_path_buf).unwrap_or_else(|| p.dir.join("build"));
    std::fs::create_dir_all(&dir)?;
    let zip = std::path::absolute(dir.join(format!("{id}-{version}.zip")))?;
    let _ = std::fs::remove_file(&zip);
    // <id>/ inside the zip, like KilnPack; the pdb stays out
    let ok = if cfg!(windows) {
        Command::new("tar").arg("-a").arg("-cf").arg(&zip).arg("--exclude=*.pdb").arg(&id).current_dir(&stage).status()
    } else {
        tools::require("zip", "packing native mods")?;
        Command::new("zip").arg("-q").arg("-r").arg(&zip).arg(&id).arg("-x").arg("*.pdb").current_dir(&stage).status()
    }
    .map(|s| s.success())
    .unwrap_or(false);
    if json {
        out::print_json(&json!({"ok": ok, "zip": if ok { Value::String(zip.display().to_string()) } else { Value::Null }}));
    } else if ok {
        println!("{}", zip.display());
    }
    Ok(if ok { 0 } else { 1 })
}

// ---- cook ----

pub fn cook(a: CookArgs, json: bool) -> Result<i32> {
    // a .kiln (a server's kiln/mods/<id>.kiln) is only read: cooked in the folder that game's Kiln.Host unpacks it into
    let package = a.project.as_deref().filter(|p| p.is_file() && kiln_manage::mod_package::is_package(p));
    let game = a.game.clone().or_else(|| package.and_then(|_| tools::client_dir()));
    let done = |r: Value| -> Result<i32> {
        if json {
            out::print_json(&r);
        }
        Ok(if r["ok"] == true { 0 } else { 1 })
    };
    let folder = match (package, &game) {
        (Some(pkg), Some(g)) => {
            let pkg = std::path::absolute(pkg)?;
            let install = kiln_manage::game::inspect(g)?;
            let (c, folder) = kiln_manage::cook::package_content(&install, &pkg)?;
            // as in the launcher's cook: Kiln.Host keeps the files of a package that ships its own assets/cooked exactly
            // as the package holds them, so a cook there would only be undone
            if c.ships_cooked() {
                out::say(json, format!("kiln: {} ships its own assets/cooked: the game loads them as they are, nothing is cooked", pkg.display()));
                return done(json!({"ok": true, "recipes": []}));
            }
            if !a.check {
                // The package's folder is unpacked again when it is not as the package holds it, and the cook writes into it: a
                // running server (found as the launcher finds the game it cooks for) reads it. The cook of a folder mod is as before.
                if kiln_manage::proc::find_game(&install)?.is_some() {
                    return Err(CliError::new("game_running", format!(
                        "the game in {} is running: stop it before cooking {}, a cook writes the folder it reads the package's files from",
                        install.path.display(), pkg.display())).into());
                }
                c.unpack(&pkg, &folder)?;
            } else if !c.complete(&folder) {
                // a check writes nothing: the folder its cook works in is not there as the package holds it yet
                if !c.cookable() {
                    out::say(json, "no cook recipes (*/cook.json) in this project");
                    return done(json!({"ok": true, "recipes": []}));
                }
                out::say(json, format!("{}: not unpacked for this game yet: cook needed", pkg.display()));
                return done(json!({"ok": false, "recipes": []}));
            }
            Some(folder)
        }
        (Some(_), None) => return Err(CliError::new("not_found", "a .kiln is cooked for a game: --game <game or server folder>").into()),
        _ => None,
    };
    let p = cook_target(folder.as_deref().or(a.project.as_deref()))?;
    let mut r = cook_project(&p, a.check, a.force, game.as_deref(), json, false)?;
    if let Some(why) = package.and_then(|pkg| kiln_manage::cook::package_changed(pkg, &p.dir)) {
        out::say(json, why);
        r["ok"] = json!(false);
    }
    done(r)
}

/// What `kiln cook` cooks: a mod project, or an installed mod's folder (the one with its kiln.mod.json, as under a server's
/// kiln/mods: a server operator cooks the mods there against the server's files, `--game <server folder>`).
fn cook_target(arg: Option<&Path>) -> Result<Project> {
    Project::find(arg).or_else(|e| {
        let dir = match arg {
            Some(p) => p.to_path_buf(),
            None => std::env::current_dir()?,
        };
        let dir = std::path::absolute(&dir).unwrap_or(dir);
        if dir.is_dir() && dir.join("kiln.mod.json").is_file() {
            return Ok(Project { kind: Kind::Native, path: dir.clone(), dir });
        }
        Err(e)
    })
}

/// The id a cook derives GUIDs from, for a project whose kiln.mod.json is made by its build.
fn cook_mod_id(p: &Project) -> Result<Option<String>> {
    if !p.dir.join("kiln.mod.json").is_file() && matches!(p.kind, Kind::Dotnet) {
        return Ok(Some(p.property("KilnModId")?).filter(|id| !id.is_empty()));
    }
    Ok(None)
}

/// Runs (or checks) every recipe of the project (kiln_manage::cook::cook_folder: the launcher cooks with the same
/// code). `auto`: called by `kiln build`: silent when nothing is to do, and a recipe whose tool or game is missing
/// only warns. `force`: every recipe is cooked, also one whose own check calls it up to date (`kiln cook --force`).
fn cook_project(p: &Project, check: bool, force: bool, game: Option<&Path>, json: bool, auto: bool) -> Result<Value> {
    use kiln_manage::cook;
    if !cook::wants_tools(&p.dir) {
        if !auto {
            out::say(json, "no cook recipes (*/cook.json) in this project");
        }
        return Ok(json!({"ok": true, "recipes": []}));
    }
    // a checkout's tools when there is one, else the copy this kiln carries; and a Python that can run them
    let tools = match tools::cook_tools() {
        Ok(t) => t,
        Err(e) if auto => {
            out::say(json, format!("kiln: recipes found but the cook tools cannot run ({e}); skipping the cook"));
            return Ok(json!({"ok": true, "recipes": []}));
        }
        Err(e) => return Err(e),
    };
    let opts = cook::CookOptions { game: game.map(Path::to_path_buf).or_else(tools::client_dir), check, mod_id: cook_mod_id(p)?, strict: !auto, force, ..Default::default() };
    // each line where the tool printed it, as when the tools' output went straight to the terminal: stderr to stderr,
    // stdout to stdout (to stderr with --json, which keeps stdout for the result)
    let r = cook::cook_folder_watched(&tools, &p.dir, &opts, &mut |err, line| if err { eprintln!("{line}") } else { out::say(json, line) }, &|| false)
        .map_err(|stop| CliError::new(stop.code, stop.message))?;
    Ok(json!({"ok": r.ok, "recipes": r.recipes}))
}

/// Update or compare the generated sound steps (the first step of a cook).
#[cfg(test)]
fn write_sound_blocks(p: &Project, json: bool, check: bool, auto: bool) -> Result<bool> {
    use kiln_manage::cook;
    let tools = tools::cook_tools()?;
    let opts = cook::CookOptions { game: None, check, mod_id: cook_mod_id(p)?, strict: !auto, ..Default::default() };
    cook::sound_blocks(&tools, &p.dir, &opts, &mut |line| out::say(json, line)).map_err(|stop| CliError::new(stop.code, stop.message).into())
}

#[cfg(test)]
mod tests {
    use super::*;

    const MAPPED: &str = r#"<?xml version="1.0" encoding="utf-8"?>
<configuration>
  <packageSources>
    <clear />
    <add key="kiln-local" value="/opt/kiln/mdk/nuget" />
    <add key="nuget.org" value="https://api.nuget.org/v3/index.json" />
  </packageSources>
  <packageSourceMapping>
    <packageSource key="kiln-local"><package pattern="Kiln.*" /></packageSource>
    <packageSource key="nuget.org"><package pattern="*" /></packageSource>
  </packageSourceMapping>
</configuration>
"#;

    /// A scratch folder with `repo/mods/MyMod/MyMod.csproj` (Kiln.Sdk, or `csproj`), and the project made from it.
    fn nuget_case(name: &str, csproj: &str) -> (PathBuf, Project) {
        let root = std::env::temp_dir().join(format!("kiln-nuget-warning-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let dir = root.join("repo/mods/MyMod");
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("MyMod.csproj");
        std::fs::write(&path, csproj).unwrap();
        (root, Project { kind: Kind::Dotnet, path, dir })
    }

    const KILN_SDK_PROJECT: &str = r#"<Project Sdk="Kiln.Sdk/0.2.0-dev.32.28"><PropertyGroup><KilnModId>my-mod</KilnModId></PropertyGroup></Project>"#;

    /// kiln#205: `kiln build` warns (never stops) when the project's nuget.config would let Kiln's packages come from nuget.org.
    #[test]
    fn build_warns_when_the_nuget_config_is_missing() {
        let (root, p) = nuget_case("missing", KILN_SDK_PROJECT);
        let w = nuget_warning_in(&p, Some(&root)).expect("a warning");
        assert!(w.contains("no nuget.config") && w.contains("`<clear />`") && w.contains("`Kiln.*`") && w.contains("frostdev.io/kiln/api/modding/mdk.html#package-sources"), "{w}");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn build_warns_when_the_nuget_config_has_no_clear() {
        let (root, p) = nuget_case("noclear", KILN_SDK_PROJECT);
        std::fs::write(p.dir.join("nuget.config"), MAPPED.replace("    <clear />\n", "")).unwrap();
        let w = nuget_warning_in(&p, Some(&root)).expect("a warning");
        assert!(w.contains("has no `<clear />`") && w.contains("MyMod/nuget.config"), "{w}");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn build_warns_when_the_nuget_config_does_not_map_kiln_to_a_folder() {
        let (root, p) = nuget_case("nomapping", KILN_SDK_PROJECT);
        let no_mapping = MAPPED.split("  <packageSourceMapping>").next().unwrap().to_string() + "</configuration>\n";
        std::fs::write(p.dir.join("nuget.config"), no_mapping).unwrap();
        let w = nuget_warning_in(&p, Some(&root)).expect("a warning");
        assert!(w.contains("no `<packageSourceMapping>`"), "{w}");
        // Kiln.* to nuget.org as well: not a folder only
        std::fs::write(p.dir.join("nuget.config"), MAPPED.replace(r#"<package pattern="*" />"#, r#"<package pattern="*" /><package pattern="Kiln.*" />"#)).unwrap();
        let w = nuget_warning_in(&p, Some(&root)).expect("a warning");
        assert!(w.contains("does not send Kiln.Sdk to a local folder only") && w.contains("it goes to nuget.org"), "{w}");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn build_does_not_warn_when_kiln_is_mapped_to_a_folder() {
        let (root, p) = nuget_case("mapped", KILN_SDK_PROJECT);
        std::fs::write(p.dir.join("nuget.config"), MAPPED).unwrap();
        assert_eq!(nuget_warning_in(&p, Some(&root)), None);
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn build_finds_the_nuget_config_in_a_parent_folder() {
        let (root, p) = nuget_case("parent", KILN_SDK_PROJECT);
        std::fs::write(root.join("repo/nuget.config"), MAPPED).unwrap();
        assert_eq!(nuget_warning_in(&p, Some(&root)), None);
        // the nearest one is the one that counts
        std::fs::write(p.dir.join("nuget.config"), MAPPED.replace("    <clear />\n", "")).unwrap();
        assert!(nuget_warning_in(&p, Some(&root)).is_some_and(|w| w.contains("has no `<clear />`")));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn build_says_nothing_about_a_project_that_restores_no_kiln_package() {
        let (root, mut p) = nuget_case("plain", r#"<Project><Import Project="../../../managed/Kiln.Sdk/Sdk/Sdk.props" /></Project>"#);
        assert_eq!(nuget_warning_in(&p, Some(&root)), None, "a repository sample imports the SDK from the checkout");
        std::fs::write(&p.path, KILN_SDK_PROJECT).unwrap();
        p.kind = Kind::Native;
        assert_eq!(nuget_warning_in(&p, Some(&root)), None, "a native mod restores nothing");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn deploy_accepts_package_opt_in() {
        use clap::Parser;
        let parsed = crate::Cli::try_parse_from(["kiln", "deploy", "--package", "--server", "/scratch/server"]);
        assert!(parsed.is_ok(), "{}", parsed.err().unwrap());
    }

    #[test]
    fn sound_blocks_are_checked_updated_and_removed_without_a_game() {
        let dir = std::env::temp_dir().join(format!("kiln-sound-check-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(dir.join("blocks")).unwrap();
        std::fs::create_dir_all(dir.join("audio")).unwrap();
        std::fs::write(dir.join("kiln.mod.json"), r#"{"id":"test-sounds"}"#).unwrap();
        std::fs::write(dir.join("audio/a.wav"), "RIFF").unwrap();
        std::fs::write(dir.join("blocks/sounds.json"), r#"{"sounds":{"ping":{"clips":["audio/a.wav"]}}}"#).unwrap();
        let p = Project { kind: Kind::Native, path: dir.clone(), dir: dir.clone() };
        assert!(!write_sound_blocks(&p, false, true, false).unwrap());
        assert!(!dir.join("assets/cook.json").exists());
        assert!(write_sound_blocks(&p, false, false, false).unwrap());
        assert!(write_sound_blocks(&p, false, true, false).unwrap());
        std::fs::remove_file(dir.join("blocks/sounds.json")).unwrap();
        assert!(!write_sound_blocks(&p, false, true, false).unwrap());
        assert!(write_sound_blocks(&p, false, false, false).unwrap());
        let doc: Value = serde_json::from_str(&std::fs::read_to_string(dir.join("assets/cook.json")).unwrap()).unwrap();
        assert_eq!(doc["steps"], json!([]));
        assert!(doc.get("blockSounds").is_none());
        // An invalid block must fail an explicit cook instead of silently cooking the old recipe.
        std::fs::write(dir.join("blocks/sounds.json"), r#"{"sounds":{"ping":{"clips":[]}}}"#).unwrap();
        assert!(write_sound_blocks(&p, false, false, false).is_err());
        std::fs::remove_dir_all(dir).unwrap();
    }
}

#[cfg(test)]
mod debug_attached_tests {
    use super::*;

    /// `kiln deploy --reload` refuses while `kiln debug --dap` holds a session on that server, before anything builds.
    #[test]
    fn deploy_reload_is_refused_while_a_debugger_is_attached() {
        let t = std::env::temp_dir().join(format!("kiln-cli-deploy-attached-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        let (proj, srv) = (t.join("Mod"), t.join("server"));
        std::fs::create_dir_all(&proj).unwrap();
        std::fs::create_dir_all(srv.join("kiln")).unwrap();
        std::fs::write(proj.join("Mod.csproj"), "<Project/>").unwrap();
        let state = kiln_manage::debug::DebugSessionState {
            identity: kiln_manage::debug::DebugIdentity {
                install_id: "i".into(),
                prefix_identity: None,
                runner_sha256: None,
                windows_pid: 32,
                creation_time_100ns: "5".into(),
                image_sha256: "a".repeat(64),
                session_nonce: "n".repeat(32),
            },
            state: kiln_manage::debug::SessionState::Running,
            session_mode: kiln_manage::debug::SessionMode::Hosted,
            reason: None,
            paused_since: None,
            max_pause_ms: None,
        };
        kiln_manage::debug::write_session(&srv, &state).unwrap();
        let args = |reload: bool| DeployArgs { project: Some(proj.join("Mod.csproj")), server: Some(srv.display().to_string()), reload, package: false, config: None, extra: vec![] };
        let e = deploy(args(true), true).unwrap_err();
        let c = e.downcast_ref::<CliError>().expect("the refusal, before any build");
        assert_eq!((c.code.as_str(), &c.detail.as_ref().unwrap()["reason"]), ("refused", &serde_json::json!("debugger_attached")));
        std::fs::remove_dir_all(&t).unwrap();
    }
}

#[cfg(test)]
mod package_cook_tests {
    use super::*;
    use std::io::Write;

    fn package(path: &Path, id: &str, extra: &[(&str, &[u8])]) {
        let mut z = zip::ZipWriter::new(std::fs::File::create(path).unwrap());
        let manifest = format!(r#"{{"id":"{id}","name":"{id}","version":"1.0.0","apiVersion":"0.2","entryAssembly":"M.dll"}}"#);
        let recipe: &[u8] = br#"{ "format": 1, "tool": "modelcook", "out": "cooked", "steps": [] }"#;
        for (name, data) in [("kiln.mod.json", manifest.as_bytes()), ("M.dll", b"code".as_slice()), ("assets/cook.json", recipe)].iter().chain(extra) {
            z.start_file(*name, zip::write::SimpleFileOptions::default()).unwrap();
            z.write_all(data).unwrap();
        }
        z.finish().unwrap();
    }

    /// `kiln cook <server>/kiln/mods/<id>.kiln --game <server>`: `--check` only says (the folder the server's Kiln unpacks
    /// the package into is not made by a check), and a package that ships its own assets/cooked is not cooked (as in the
    /// launcher: Kiln.Host keeps those files exactly as the package holds them). Neither runs a cook tool.
    #[test]
    fn a_packages_check_writes_nothing_and_one_that_ships_cooked_files_is_left_as_it_is() {
        let t = std::env::temp_dir().join(format!("kiln-cli-cook-package-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        let srv = t.join("server");
        std::fs::create_dir_all(srv.join("kiln/mods")).unwrap();
        std::fs::write(srv.join("enshrouded_server.exe"), b"").unwrap();
        let args = |pkg: &Path, check: bool| CookArgs { project: Some(pkg.to_path_buf()), check, force: false, game: Some(srv.clone()) };

        let ledger = srv.join("kiln/mods/ledger.kiln");
        package(&ledger, "ledger", &[]);
        let checked = cook(args(&ledger, true), true);
        assert!(!srv.join("kiln/data").exists(), "a check writes nothing into the server");
        assert_eq!(checked.unwrap(), 1, "not unpacked for this server yet: a cook is needed");

        let shipped = srv.join("kiln/mods/shipped.kiln");
        package(&shipped, "shipped", &[("assets/cooked/model.bin", b"made by its author")]);
        let left = cook(args(&shipped, false), true);
        assert!(!srv.join("kiln/data").exists(), "nothing to unpack for a cook");
        assert_eq!(left.unwrap(), 0);
        std::fs::remove_dir_all(&t).unwrap();
    }

    /// While that server runs, `kiln cook <package> --game <server>` refuses before it unpacks anything (its folder is
    /// unpacked again when it is not as the package holds it, under the server that reads it); a check, which writes
    /// nothing, still answers. The server is a copy of sleep named like it, its working folder the server's.
    #[cfg(target_os = "linux")]
    #[test]
    fn a_package_is_not_cooked_while_its_server_runs() {
        let t = std::env::temp_dir().join(format!("kiln-cli-cook-package-running-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        let srv = t.join("server");
        std::fs::create_dir_all(srv.join("kiln/mods")).unwrap();
        let exe = srv.join("enshrouded_server.exe");
        std::fs::copy("/bin/sleep", &exe).unwrap();
        let ledger = srv.join("kiln/mods/ledger.kiln");
        package(&ledger, "ledger", &[]);
        let args = |check: bool| CookArgs { project: Some(ledger.clone()), check, force: false, game: Some(srv.clone()) };

        let mut running = std::process::Command::new(&exe).arg("60").current_dir(&srv).spawn().unwrap();
        let game = kiln_manage::game::inspect(&srv).unwrap();
        let t0 = std::time::Instant::now();
        while kiln_manage::proc::find_game(&game).unwrap().is_none() {
            assert!(t0.elapsed().as_secs() < 5, "the stand-in never showed");
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
        let refused = cook(args(false), true);
        let checked = cook(args(true), true);
        running.kill().unwrap();
        running.wait().unwrap();
        let e = refused.expect_err("a running server is not cooked for");
        assert!(e.to_string().contains("is running: stop it before cooking"), "{e}");
        assert_eq!(e.downcast_ref::<CliError>().map(|e| e.code.as_str()), Some("game_running"));
        assert!(!srv.join("kiln/data").exists(), "nothing was unpacked under the running server");
        assert_eq!(checked.unwrap(), 1, "a check still says that a cook is needed");
        std::fs::remove_dir_all(&t).unwrap();
    }
}
