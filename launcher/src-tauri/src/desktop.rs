//! The launcher's window icon on Linux taskbars, docks and app menus.
//!
//! Wayland bars and docks (GNOME's dash, Hyprland bars such as Omarchy's and Waybar, KDE's taskbar) find a window's
//! icon through its app id: the `.desktop` file named after it (or one whose `StartupWMClass` is that id), then that
//! file's `Icon=` name in the icon theme. GTK 3 sends no icon of its own on Wayland.
//! - The app id: GTK uses GLib's program name, the executable's name unless set. [`set_app_id`] sets it to
//!   [`APP_ID`] (`kiln-launcher`) before GTK starts, so it never depends on how the launcher was started. Tauri's
//!   `enableGTKAppId` would make it `io.frostdev.kiln.launcher`, but it also makes GTK claim that name on the session
//!   bus, one instance only; the launcher hands nxm links between its own processes itself (commands/nexus.rs).
//! - The deb and rpm install `Kiln Launcher.desktop` (Tauri names it after the product), `StartupWMClass=kiln-launcher`,
//!   `Icon=kiln-launcher` and the hicolor icons 16 to 512 px plus scalable.
//! - An AppImage installs nothing. When the launcher runs as one, [`start`] writes the entry itself (on by default;
//!   Settings, Appearance, "Kiln Launcher in the app menu" removes it and remembers that): `kiln-launcher.desktop` in
//!   `$XDG_DATA_HOME/applications` (`Exec` and `TryExec` the AppImage's path, rewritten when the AppImage moved; menus
//!   hide the entry while that file is gone) and `kiln-launcher.png` / `.svg` in `$XDG_DATA_HOME/icons/hicolor`. It
//!   also registers the two package types (`.kiln` mods, `.kilnpack` modpacks): their shared-mime-info XML in
//!   `$XDG_DATA_HOME/mime/packages`, their file icons in `hicolor/<size>/mimetypes` ([`FILE_TYPES`]) and Kiln's entry as
//!   their default in `$XDG_CONFIG_HOME/mimeapps.list` unless the player chose another program ([`defaults`]). Never a
//!   system folder, and never replaces a `kiln-launcher.desktop` it did not write unless the player turns the switch on
//!   (the [`MARK`] line tells them apart). The deb ships the same XML, icons and `MimeType=`/`%f` entry
//!   (tauri.conf.json `bundle.linux.deb`, linux/kiln-launcher.desktop.hbs).
//! - An AppImage integrator (Gear Lever, AppImageLauncher, appimaged) adds its own entry: then Kiln writes none and
//!   removes its own marked one, so the menu shows Kiln once (kiln#156). [`Integration::find`] knows it from
//!   `DESKTOPINTEGRATION` in the environment or from another visible entry in the XDG applications folders whose `Exec`
//!   or `TryExec` names the same AppImage once links are resolved (/home is a link to /var/home on Bazzite and Fedora
//!   Atomic). The icons stay: the nxm and kiln:// handler entries (nexus/handler.rs, crucible/links.rs, NoDisplay and
//!   never touched here) name `Icon=kiln-launcher`.
//! docs/kiln/launcher/app.md, "Taskbar icon and app menu".

use kiln_manage::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// The window's Wayland app id and X11 WM_CLASS name; the AppImage entry's file name and the icon's name.
pub const APP_ID: &str = "kiln-launcher";
pub const DESKTOP_ID: &str = "kiln-launcher.desktop";
/// The line that marks an entry Kiln wrote.
pub const MARK: &str = "X-Kiln-Desktop-Entry=1";

/// The hicolor sizes and their PNGs (the bundle's icons, tauri.conf.json `bundle.icon`).
pub const ICONS: &[(u32, &[u8])] = &[
    (16, include_bytes!("../icons/16x16.png")),
    (24, include_bytes!("../icons/24x24.png")),
    (32, include_bytes!("../icons/32x32.png")),
    (48, include_bytes!("../icons/48x48.png")),
    (64, include_bytes!("../icons/64x64.png")),
    (128, include_bytes!("../icons/128x128.png")),
    (256, include_bytes!("../icons/256x256.png")),
    (512, include_bytes!("../icons/icon.png")),
];
/// branding/logo/app-icon.svg
pub const SCALABLE: &[u8] = include_bytes!("../icons/icon.svg");

/// A package type's file icons (branding/filetypes; read by file name only, so new art under the same names needs no
/// code change): hicolor `mimetypes` icons named after the shared-mime-info type (`application/vnd.kiln.mod+zip` -> `application-vnd.kiln.mod+zip`), the name file managers look up.
/// The XML's `<generic-icon>` is that name too: GTK would draw a theme's generic package icon first ([`is_our_types`]).
pub struct FileType {
    pub mime: &'static str,
    pub pngs: &'static [(u32, &'static [u8])],
    pub svg: &'static [u8],
}

impl FileType {
    pub fn icon_name(&self) -> String {
        self.mime.replace('/', "-")
    }
}

macro_rules! file_icons {
    ($name:literal) => {
        &[
            (16, include_bytes!(concat!("../icons/filetypes/", $name, "-16.png"))),
            (24, include_bytes!(concat!("../icons/filetypes/", $name, "-24.png"))),
            (32, include_bytes!(concat!("../icons/filetypes/", $name, "-32.png"))),
            (48, include_bytes!(concat!("../icons/filetypes/", $name, "-48.png"))),
            (64, include_bytes!(concat!("../icons/filetypes/", $name, "-64.png"))),
            (128, include_bytes!(concat!("../icons/filetypes/", $name, "-128.png"))),
            (256, include_bytes!(concat!("../icons/filetypes/", $name, "-256.png"))),
            (512, include_bytes!(concat!("../icons/filetypes/", $name, "-512.png"))),
        ]
    };
}

/// `.kiln` (a Kiln mod) and `.kilnpack` (a Crucible modpack): linux/io.frostdev.kiln.packages.xml.
pub const FILE_TYPES: &[FileType] = &[
    FileType { mime: kiln_manage::mod_package::MIME, pngs: file_icons!("kiln-mod"), svg: include_bytes!("../icons/filetypes/kiln-mod.svg") },
    FileType { mime: "application/vnd.kiln.pack+zip", pngs: file_icons!("kiln-pack"), svg: include_bytes!("../icons/filetypes/kiln-pack.svg") },
];

/// Windows: the AppUserModelID Tauri's installer gives the Start menu and desktop shortcuts (the bundle identifier).
pub const WINDOWS_APP_ID: &str = "io.frostdev.kiln.launcher";

/// Windows, before the window: the process takes the shortcuts' AppUserModelID, so a pinned shortcut and the
/// running window are one taskbar button, with the shortcut's (the exe's) icon. A start without the installer's
/// shortcuts (a copied exe) is unaffected.
#[cfg(windows)]
pub fn set_app_user_model_id() {
    #[link(name = "shell32")]
    unsafe extern "system" {
        fn SetCurrentProcessExplicitAppUserModelID(id: *const u16) -> i32;
    }
    let id: Vec<u16> = WINDOWS_APP_ID.encode_utf16().chain([0]).collect();
    // SAFETY: a NUL-terminated UTF-16 string that outlives the call; a failure only leaves the default id.
    unsafe {
        SetCurrentProcessExplicitAppUserModelID(id.as_ptr());
    }
}

/// GLib's program name, before GTK starts: the Wayland app id and X11 WM_CLASS are [`APP_ID`] whatever the
/// executable is called or however it was started (AppImage, deb, a copy, a symlink).
#[cfg(target_os = "linux")]
pub fn set_app_id() {
    webkit2gtk::glib::set_prgname(Some(APP_ID));
}

// ---------------------------------------------------------------- where

/// The user's applications and hicolor folders (tests: a temporary home).
#[derive(Debug, Clone)]
pub struct Places {
    pub home: PathBuf,
    pub data_home: PathBuf,
    /// `$XDG_CONFIG_HOME`: mimeapps.list, the player's default programs per file type.
    pub config_home: PathBuf,
}

impl Places {
    /// `$XDG_DATA_HOME` (absolute only, per the spec), else `~/.local/share`.
    pub fn from_env() -> Places {
        let home = kiln_manage::util::home();
        let data_home = std::env::var_os("XDG_DATA_HOME")
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
            .unwrap_or_else(|| home.join(".local/share"));
        let config_home = std::env::var_os("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
            .unwrap_or_else(|| home.join(".config"));
        Places { home, data_home, config_home }
    }
    pub fn desktop_file(&self) -> PathBuf {
        self.data_home.join("applications").join(DESKTOP_ID)
    }
    fn hicolor(&self) -> PathBuf {
        self.data_home.join("icons/hicolor")
    }
    /// Every icon file and the bytes Kiln puts there.
    pub fn icons(&self) -> Vec<(PathBuf, &'static [u8])> {
        let h = self.hicolor();
        let mut v: Vec<_> = ICONS.iter().map(|(s, b)| (h.join(format!("{s}x{s}/apps/{APP_ID}.png")), *b)).collect();
        v.push((h.join(format!("scalable/apps/{APP_ID}.svg")), SCALABLE));
        for t in FILE_TYPES {
            let name = t.icon_name();
            v.extend(t.pngs.iter().map(|(s, b)| (h.join(format!("{s}x{s}/mimetypes/{name}.png")), *b)));
            v.push((h.join(format!("scalable/mimetypes/{name}.svg")), t.svg));
        }
        v
    }
    /// Only a data folder in the user's home folder (never /usr/share or another system folder, also not with an odd
    /// XDG_DATA_HOME or HOME=/). A home under /var (/var/home/<user> on Fedora Atomic, Bazzite) is a home.
    fn check(&self) -> Result<()> {
        let home = kiln_manage::util::clean(&self.home);
        let d = kiln_manage::util::clean(&self.data_home);
        let dotted = d.components().any(|c| matches!(c, std::path::Component::ParentDir));
        if !home.is_absolute() || home.parent().is_none() || !d.is_absolute() || dotted || !d.starts_with(&home) {
            return Err(Error::new(ErrorCode::Refused, format!("{} is not in your home folder: Kiln writes no app menu entry there.", d.display())));
        }
        // Check from HOME, not data_home: data_home itself may be a link. Preflight every
        // destination before any write or removal, including the cache tools' output folders.
        for path in [self.desktop_file(), self.data_home.join(PACKAGE_TYPES_XML), self.hicolor().join("icon-theme.cache")]
            .into_iter().chain(self.icons().into_iter().map(|(path, _)| path))
        {
            kiln_manage::engine_mods::refuse_symlink_path(&self.home, &path)?;
        }
        Ok(())
    }
}

// ---------------------------------------------------------------- the entry

/// A string value per the Desktop Entry spec (only `\` needs escaping in a path without control characters).
fn string_value(s: &str) -> String {
    s.replace('\\', "\\\\")
}

/// The entry for an AppImage at `appimage`.
pub fn entry(appimage: &Path) -> Result<String> {
    let path = appimage.to_str().ok_or_else(|| Error::invalid(format!("{}: the AppImage's path is not UTF-8", appimage.display())))?;
    if !appimage.is_absolute() || path.chars().any(char::is_control) {
        return Err(Error::invalid(format!("{path:?}: the AppImage's path must be absolute, without control characters")));
    }
    Ok(format!(
        "[Desktop Entry]\nType=Application\nVersion=1.5\nName=Kiln Launcher\nGenericName=Mod launcher\n\
         Comment=Mods for Enshrouded: install Kiln, manage mods, play, run servers\n\
         Exec={exec} %f\nMimeType=application/vnd.kiln.mod+zip;application/vnd.kiln.pack+zip;\nTryExec={try_exec}\nIcon={APP_ID}\nStartupWMClass={APP_ID}\nTerminal=false\nCategories=Game;\n\
         Keywords=Enshrouded;Kiln;mods;modding;\n{MARK}\n",
        exec = kiln_manage::nexus::handler::exec_quote(path),
        try_exec = string_value(path),
    ))
}

/// The `kiln-launcher.desktop` there now.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Found {
    None,
    /// Kiln's (it has [`MARK`] in its group); its text.
    Ours(String),
    /// Someone else's: another AppImage tool's, the player's own.
    Foreign,
}

pub fn found(p: &Places) -> Found {
    let f = p.desktop_file();
    match std::fs::symlink_metadata(&f) {
        Err(_) => Found::None,
        Ok(m) if !m.is_file() => Found::Foreign,
        Ok(_) => match std::fs::read_to_string(&f) {
            Ok(t) if is_ours(&t) => Found::Ours(t),
            _ => Found::Foreign,
        },
    }
}

fn is_ours(text: &str) -> bool {
    let mut group = "";
    for l in text.lines().map(str::trim) {
        if l.starts_with('[') {
            group = l;
        } else if group == "[Desktop Entry]" && l == MARK {
            return true;
        }
    }
    false
}

/// What [`install`] did.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Done {
    /// Everything was there already, as it should be.
    Nothing,
    /// The entry is new (or replaced someone else's: `replace` was true).
    Written,
    /// Kiln's entry pointed somewhere else (the AppImage moved), or an icon was missing or old.
    Updated,
    /// Someone else's `kiln-launcher.desktop` is there and `replace` was false: nothing written.
    Foreign,
    /// An AppImage integrator already put this AppImage in the app menu: no entry of Kiln's (`removed`: Kiln's went).
    Integrated { removed: bool },
}

const PACKAGE_TYPES: &[u8] = include_bytes!("../linux/io.frostdev.kiln.packages.xml");

fn database_command(tool: &str, dir: &Path) -> std::process::Command {
    // Resolve the name using the cleaned PATH as well as cleaning the child's environment.
    // Looking it up with util::which first can select a binary inside the AppImage.
    let mut command = kiln_manage::hostenv::command(tool);
    command.current_dir(dir).stdin(std::process::Stdio::null());
    command
}

fn refresh_database(tool: &str, dir: &Path) {
    let _ = database_command(tool, dir).arg(dir).output();
}

/// Where the package types' XML goes, under `$XDG_DATA_HOME` (the AppImage) or a `$XDG_DATA_DIRS` folder (the packages).
const PACKAGE_TYPES_XML: &str = "mime/packages/io.frostdev.kiln.packages.xml";

/// The XML older launchers wrote, byte for byte. 0.2.0-dev.32.23's had no comments and no fallback icon.
/// 0.2.0-dev.32.24's fallback was `package-x-generic`: GTK tries every name of a type's icon in the player's theme
/// before hicolor, so Adwaita's package icon won over Kiln's. Each type's fallback is now its own icon name
/// (linux/test_icon_lookup.py).
const SHIPPED_PACKAGE_TYPES: [&str; 2] = [
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n  <mime-type type=\"application/vnd.kiln.mod+zip\">\n    <sub-class-of type=\"application/zip\"/>\n    <glob pattern=\"*.kiln\"/>\n  </mime-type>\n  <mime-type type=\"application/vnd.kiln.pack+zip\">\n    <sub-class-of type=\"application/zip\"/>\n    <glob pattern=\"*.kilnpack\"/>\n  </mime-type>\n</mime-info>\n",
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n  <mime-type type=\"application/vnd.kiln.mod+zip\">\n    <comment>Kiln mod</comment>\n    <sub-class-of type=\"application/zip\"/>\n    <generic-icon name=\"package-x-generic\"/>\n    <glob pattern=\"*.kiln\"/>\n  </mime-type>\n  <mime-type type=\"application/vnd.kiln.pack+zip\">\n    <comment>Crucible modpack</comment>\n    <sub-class-of type=\"application/zip\"/>\n    <generic-icon name=\"package-x-generic\"/>\n    <glob pattern=\"*.kilnpack\"/>\n  </mime-type>\n</mime-info>\n",
];

/// An XML that defines Kiln's package types: this launcher's or an older one's ([`SHIPPED_PACKAGE_TYPES`]), spacing
/// aside; the AppImage replaces it with the current one.
fn is_our_types(b: &[u8]) -> bool {
    let Ok(text) = std::str::from_utf8(b) else { return false };
    let current = std::str::from_utf8(PACKAGE_TYPES).expect("embedded XML");
    let lines = |s: &str| s.lines().map(str::trim).filter(|l| !l.is_empty()).map(str::to_owned).collect::<Vec<_>>();
    // A matching MIME name is not ownership: a player may have customized the definition.
    std::iter::once(current).chain(SHIPPED_PACKAGE_TYPES).any(|v| lines(text) == lines(v))
}

/// A start of the deb or the rpm (not an AppImage). The package's XML in a `$XDG_DATA_DIRS` folder defines the types,
/// but one an AppImage of Kiln's wrote into `$XDG_DATA_HOME` comes first (the user's MIME database wins), and 32.23's and
/// 32.24's keep Adwaita's icon. It goes only when it is byte for byte a file Kiln wrote (this launcher's or an older
/// one's), and the user's database is rebuilt; a changed file stays. Without a package's copy (a portable or
/// development build) nothing goes: the home folder's would be the only definition. True: it went.
fn package_types_left_behind(p: &Places, data_dirs: &[PathBuf]) -> Result<bool> {
    let path = p.data_home.join(PACKAGE_TYPES_XML);
    if std::fs::symlink_metadata(&path).is_err() {
        return Ok(false);
    }
    // the home folder's own file, also through a data dir that is (or links to) the data home, is not a package's
    let own = resolved(&path);
    if !data_dirs.iter().map(|d| d.join(PACKAGE_TYPES_XML)).any(|f| f.is_file() && resolved(&f) != own) {
        return Ok(false);
    }
    p.check()?;
    let Ok(b) = std::fs::read(&path) else { return Ok(false) };
    if b != PACKAGE_TYPES && !SHIPPED_PACKAGE_TYPES.iter().any(|v| v.as_bytes() == b) {
        return Ok(false);
    }
    std::fs::remove_file(&path).map_err(kiln_manage::util::io_at(&path, "removing"))?;
    refresh_database("update-mime-database", &p.data_home.join("mime"));
    Ok(true)
}

// The desktop file says which types we open; shared-mime-info maps their filename extensions to those types.
fn package_types(p: &Places, install: bool) -> Result<bool> {
    let dir = p.data_home.join("mime");
    let path = p.data_home.join(PACKAGE_TYPES_XML);
    kiln_manage::engine_mods::refuse_symlink_path(&p.data_home, &path)?;
    match std::fs::read(&path) {
        Ok(b) if install && b == PACKAGE_TYPES => return Ok(false),
        Ok(b) if is_our_types(&b) => if install { replace_file(&path, PACKAGE_TYPES)? } else { std::fs::remove_file(&path)? },
        Err(e) if install && e.kind() == std::io::ErrorKind::NotFound => replace_file(&path, PACKAGE_TYPES)?,
        _ => return Ok(false), // removed, or not ours
    }
    refresh_database("update-mime-database", &dir);
    Ok(true)
}

/// Writes the entry and the icons, or brings them up to date. Only what differs is written.
pub fn install(p: &Places, appimage: &Path, replace: bool) -> Result<Done> {
    p.check()?;
    let text = entry(appimage)?;
    let before = found(p);
    if before == Found::Foreign && !replace {
        return Ok(Done::Foreign);
    }
    let icons_changed = icons(p)? | package_types(p, true)? | defaults(p, true);
    Ok(match before {
        Found::Ours(t) if t == text => if icons_changed { Done::Updated } else { Done::Nothing },
        Found::Ours(_) => {
            replace_file(&p.desktop_file(), text.as_bytes())?;
            refresh_database("update-desktop-database", &p.data_home.join("applications"));
            Done::Updated
        }
        Found::None | Found::Foreign => {
            replace_file(&p.desktop_file(), text.as_bytes())?;
            refresh_database("update-desktop-database", &p.data_home.join("applications"));
            Done::Written
        }
    })
}

/// Writes the icons that are missing or differ. True: one did.
fn icons(p: &Places) -> Result<bool> {
    let mut changed = false;
    for (path, bytes) in p.icons() {
        if std::fs::read(&path).ok().as_deref() != Some(bytes) {
            replace_file(&path, bytes)?;
            changed = true;
        }
    }
    if changed {
        icon_cache(&p.hicolor());
    }
    Ok(changed)
}

/// Removes Kiln's entry and unchanged icons. A player's replacement icon stays, even if our entry is still there.
/// True: something went.
pub fn remove(p: &Places) -> Result<bool> {
    p.check()?;
    let ours = matches!(found(p), Found::Ours(_));
    let mut removed = package_types(p, false)?;
    removed |= defaults(p, false);
    if ours {
        let f = p.desktop_file();
        std::fs::remove_file(&f).map_err(kiln_manage::util::io_at(&f, "removing"))?;
        refresh_database("update-desktop-database", &p.data_home.join("applications"));
        removed = true;
    }
    let all = p.icons();
    for (path, bytes) in all.iter() {
        let Ok(m) = std::fs::symlink_metadata(path) else { continue };
        if !m.is_file() {
            continue;
        }
        if std::fs::read(path).is_ok_and(|b| b == *bytes) {
            std::fs::remove_file(path).map_err(kiln_manage::util::io_at(path, "removing"))?;
            removed = true;
        }
    }
    if removed {
        icon_cache(&p.hicolor());
    }
    Ok(removed)
}

/// A file in a folder that is not Kiln's alone: a fresh temporary name, never through a link.
fn replace_file(path: &Path, bytes: &[u8]) -> Result<()> {
    if std::fs::symlink_metadata(path).is_ok_and(|m| m.is_dir()) {
        return Err(Error::new(ErrorCode::Refused, format!("{} is a folder", path.display())));
    }
    kiln_manage::util::write_atomic_exclusive(path, bytes)
}

/// GTK trusts `hicolor/icon-theme.cache` while it is newer than the folder: a new icon in a size folder would stay
/// unseen. The folder's time moves on (the cache is out of date, so it is not used), and an existing cache is rebuilt
/// when gtk-update-icon-cache is there. Kiln never creates a cache.
fn icon_cache(hicolor: &Path) {
    if let Ok(f) = std::fs::File::open(hicolor) {
        let _ = f.set_modified(std::time::SystemTime::now());
    }
    if hicolor.join("icon-theme.cache").is_file() {
        let _ = database_command("gtk-update-icon-cache", hicolor).args(["-q", "-t", "-f"]).arg(hicolor)
            .stdin(std::process::Stdio::null()).stdout(std::process::Stdio::null()).stderr(std::process::Stdio::null()).status();
    }
}

// ---------------------------------------------------------------- default program for the package types

const DEFAULTS_GROUP: &str = "[Default Applications]";
const DEFAULT_MARK: &str = "# X-Kiln-Package-Default=";

/// mimeapps.list's text with Kiln's entry as the default for each package type that has none (`add`), or without the
/// lines that name Kiln's entry alone (`!add`). A type the player gave another program stays theirs, whatever the
/// program. None: nothing to change.
pub fn defaults_text(text: &str, add: bool) -> Option<String> {
    defaults_text_reserved(text, add, &[])
}

fn defaults_text_reserved(text: &str, add: bool, reserved: &[&str]) -> Option<String> {
    let ours = |v: &str| v.trim().trim_end_matches(';') == DESKTOP_ID;
    let mut lines: Vec<String> = text.lines().map(str::to_owned).collect();
    let mut group = String::new();
    let (mut start, mut end) = (None, None); // the group's header line, the index after its last line
    let mut present: Vec<&str> = Vec::new();
    let mut drop: Vec<usize> = Vec::new();
    for (i, l) in lines.iter().enumerate() {
        let t = l.trim();
        if t.starts_with('[') {
            group = t.to_owned();
            if group == DEFAULTS_GROUP && start.is_none() {
                start = Some(i);
            }
            continue;
        }
        if group != DEFAULTS_GROUP {
            continue;
        }
        if !t.is_empty() {
            end = Some(i + 1);
        }
        let Some((k, v)) = t.split_once('=') else { continue };
        if let Some(ft) = FILE_TYPES.iter().find(|f| f.mime == k.trim()) {
            present.push(ft.mime);
            if !add && i > 0 && lines[i - 1] == format!("{DEFAULT_MARK}{}", ft.mime) {
                drop.push(i - 1);
                if ours(v) { drop.push(i); }
            }
        }
    }
    if !add {
        if drop.is_empty() {
            return None;
        }
        for i in drop.into_iter().rev() {
            lines.remove(i);
        }
    } else {
        let missing: Vec<String> = FILE_TYPES.iter().filter(|f| !present.contains(&f.mime) && !reserved.contains(&f.mime))
            .flat_map(|f| [format!("{DEFAULT_MARK}{}", f.mime), format!("{}={DESKTOP_ID};", f.mime)]).collect();
        if missing.is_empty() {
            return None;
        }
        match (start, end) {
            (Some(s), e) => {
                let at = e.unwrap_or(s + 1);
                lines.splice(at..at, missing);
            }
            (None, _) => {
                if lines.last().is_some_and(|l| !l.trim().is_empty()) {
                    lines.push(String::new());
                }
                lines.push(DEFAULTS_GROUP.to_owned());
                lines.extend(missing);
            }
        }
    }
    let mut out = lines.join("\n");
    out.push('\n');
    Some(out)
}

/// Every other mimeapps.list location in the MIME Apps specification. Conservatively preserve
/// a choice in any of them, including desktop-specific and legacy user files.
fn default_sources(p: &Places) -> Vec<PathBuf> {
    let desktops: Vec<_> = std::env::var("XDG_CURRENT_DESKTOP").unwrap_or_default().split(':')
        .filter(|s| !s.is_empty() && s.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_'))
        .map(str::to_ascii_lowercase).collect();
    let mut dirs = vec![p.config_home.clone()];
    let config_dirs = std::env::var_os("XDG_CONFIG_DIRS").filter(|v| !v.is_empty()).unwrap_or_else(|| "/etc/xdg".into());
    dirs.extend(std::env::split_paths(&config_dirs).filter(|d| d.is_absolute()));
    dirs.extend(Integration::dirs_for(&p.data_home, std::env::var_os("XDG_DATA_DIRS").as_deref()));
    dirs.into_iter().flat_map(|d| {
        desktops.iter().map(|desktop| d.join(format!("{desktop}-mimeapps.list")))
            .chain([d.join("mimeapps.list")]).collect::<Vec<_>>()
    }).filter(|f| *f != p.config_home.join("mimeapps.list")).collect()
}

fn reserved_defaults(sources: &[PathBuf]) -> Vec<&'static str> {
    let mut reserved = Vec::new();
    for source in sources {
        let Some(text) = read_small(source) else { continue };
        let mut group = "";
        for line in text.lines().map(str::trim) {
            if line.starts_with('[') { group = line; }
            if group != DEFAULTS_GROUP { continue; }
            if let Some((key, value)) = line.split_once('=')
                && !value.trim().trim_matches(';').is_empty()
                && let Some(ft) = FILE_TYPES.iter().find(|ft| ft.mime == key.trim())
                && !reserved.contains(&ft.mime)
            { reserved.push(ft.mime); }
        }
    }
    reserved
}

/// Kiln's entry as the default program for `.kiln` and `.kilnpack` (`add`), or that default taken back. Only in a
/// config folder inside the home folder, and never through a linked mimeapps.list (a dotfiles manager's): left as it
/// is. True: the file changed.
fn defaults(p: &Places, add: bool) -> bool {
    let home = kiln_manage::util::clean(&p.home);
    let c = kiln_manage::util::clean(&p.config_home);
    if !c.is_absolute() || !c.starts_with(&home) || c == home || c.components().any(|x| matches!(x, std::path::Component::ParentDir)) {
        return false;
    }
    let f = c.join("mimeapps.list");
    if kiln_manage::engine_mods::refuse_symlink_path(&home, &f).is_err() {
        return false;
    }
    let text = match std::fs::symlink_metadata(&f) {
        Ok(m) if !m.is_file() || m.len() > 1024 * 1024 => return false,
        Ok(_) => match std::fs::read_to_string(&f) {
            Ok(t) => t,
            Err(_) => return false,
        },
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
        Err(_) => return false,
    };
    let reserved = if add { reserved_defaults(&default_sources(p)) } else { Vec::new() };
    match defaults_text_reserved(&text, add, &reserved) {
        Some(new) => replace_file(&f, new.as_bytes()).is_ok(),
        None => false,
    }
}

// ---------------------------------------------------------------- AppImage integrators

/// Who already put this AppImage in the app menu, so Kiln writes no second entry (kiln#156).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Integrator {
    /// `DESKTOPINTEGRATION` is set: Gear Lever, AppImageLauncher or appimaged started the AppImage (their value).
    Env(String),
    /// Another app menu entry starts the same AppImage (its file).
    Entry(PathBuf),
}

/// What tells Kiln an integrator is at work.
#[derive(Debug, Clone, Default)]
pub struct Integration {
    /// `$DESKTOPINTEGRATION`.
    pub env: Option<String>,
    /// The applications folders, most important first.
    pub dirs: Vec<PathBuf>,
}

impl Integration {
    pub fn from_env(p: &Places) -> Integration {
        Integration {
            env: std::env::var_os("DESKTOPINTEGRATION").map(|v| v.to_string_lossy().into_owned()),
            dirs: Integration::dirs_for(&p.data_home, std::env::var_os("XDG_DATA_DIRS").as_deref()),
        }
    }

    /// `<data home>/applications`, then `<each XDG_DATA_DIRS entry>/applications` (absolute ones only; unset or empty:
    /// /usr/local/share:/usr/share, per the Base Directory spec).
    pub fn dirs_for(data_home: &Path, data_dirs: Option<&std::ffi::OsStr>) -> Vec<PathBuf> {
        let mut v = vec![data_home.join("applications")];
        for d in xdg_data_dirs(data_dirs) {
            let a = d.join("applications");
            if !v.contains(&a) {
                v.push(a);
            }
        }
        v
    }

    /// The integrator that already put `appimage` in the app menu, if any:
    /// - `DESKTOPINTEGRATION` set (not empty, `0`, `false` or `no`): the AppImage convention Gear Lever, AppImageLauncher
    ///   and appimaged follow when they start an AppImage they integrated;
    /// - an app menu entry (Type=Application, not NoDisplay, not Hidden, not shadowed by an earlier folder's file with
    ///   the same desktop id, not Kiln's own marked entry, not under Kiln's own desktop id `kiln-launcher.desktop`) whose
    ///   `Exec` or `TryExec` names the same file once both paths are resolved (/home a link to /var/home on Fedora Atomic
    ///   and Bazzite).
    pub fn find(&self, appimage: &Path) -> Option<Integrator> {
        if let Some(v) = self.env.as_deref().map(str::trim)
            && !v.is_empty()
            && !["0", "false", "no"].iter().any(|n| v.eq_ignore_ascii_case(n))
        {
            return Some(Integrator::Env(v.to_string()));
        }
        let ours = resolved(appimage);
        let mut seen = std::collections::HashSet::new();
        for dir in &self.dirs {
            let mut files = Vec::new();
            desktop_files(dir, "", 0, &mut files);
            for (id, file) in files {
                // the first folder's file with a desktop id is the one menus show (or hide). Kiln's own id is never
                // another entry, whoever wrote it: menus show one entry under it (Kiln's in the user's folder shadows a
                // package's), and someone else's kiln-launcher.desktop there is `Found::Foreign`, left as it is and
                // offered for replacing in Settings, as before #156
                if !seen.insert(id.clone()) || id == DESKTOP_ID {
                    continue;
                }
                if let Some(text) = read_small(&file)
                    && starts(&text, &ours)
                {
                    return Some(Integrator::Entry(file));
                }
            }
        }
        None
    }
}

/// `$XDG_DATA_DIRS`'s folders, cleaned (absolute ones only; unset or empty: /usr/local/share:/usr/share, per the Base
/// Directory spec).
fn xdg_data_dirs(list: Option<&std::ffi::OsStr>) -> Vec<PathBuf> {
    let list = list.filter(|v| !v.is_empty()).unwrap_or(std::ffi::OsStr::new("/usr/local/share:/usr/share"));
    std::env::split_paths(list).filter(|d| d.is_absolute()).map(|d| kiln_manage::util::clean(&d)).collect()
}

/// A path with its links resolved; a missing file: lexically cleaned.
fn resolved(p: &Path) -> PathBuf {
    std::fs::canonicalize(p).unwrap_or_else(|_| kiln_manage::util::clean(p))
}

/// The `.desktop` files in an applications folder and its subfolders, with their desktop ids (`vendor/x.desktop` is
/// `vendor-x.desktop`), sorted. Linked subfolders are not followed.
fn desktop_files(dir: &Path, prefix: &str, depth: u32, out: &mut Vec<(String, PathBuf)>) {
    let Ok(rd) = std::fs::read_dir(dir) else { return };
    let mut entries: Vec<_> = rd.flatten().collect();
    entries.sort_by_key(|e| e.file_name());
    for e in entries {
        let Some(name) = e.file_name().to_str().map(str::to_owned) else { continue };
        let Ok(t) = e.file_type() else { continue };
        if t.is_dir() {
            if depth < 4 {
                desktop_files(&e.path(), &format!("{prefix}{name}-"), depth + 1, out);
            }
        } else if name.ends_with(".desktop") {
            out.push((format!("{prefix}{name}"), e.path()));
        }
    }
}

/// A desktop file's text (none over 256 KiB: no entry is that big).
fn read_small(f: &Path) -> Option<String> {
    let m = std::fs::metadata(f).ok()?;
    if !m.is_file() || m.len() > 256 * 1024 {
        return None;
    }
    std::fs::read_to_string(f).ok()
}

/// A visible application entry, not Kiln's, whose `Exec` (any argument) or `TryExec` is the file at `ours` (resolved).
fn starts(text: &str, ours: &Path) -> bool {
    let (mut group, mut app, mut hidden, mut mark) = ("", false, false, false);
    let mut paths: Vec<String> = Vec::new();
    for l in text.lines().map(str::trim) {
        if l.starts_with('[') {
            group = l;
            continue;
        }
        if group != "[Desktop Entry]" {
            continue;
        }
        if l == MARK {
            mark = true;
            continue;
        }
        let Some((k, v)) = l.split_once('=') else { continue };
        let v = unescape(v.trim());
        match k.trim() {
            "Type" => app = v == "Application",
            "NoDisplay" | "Hidden" if v == "true" => hidden = true,
            "TryExec" => paths.push(v),
            "Exec" => paths.extend(exec_args(&v).into_iter().filter(|a| !a.starts_with('%'))),
            _ => {}
        }
    }
    app && !hidden && !mark
        && paths.iter().map(Path::new).filter(|p| p.is_absolute()).any(|p| resolved(p) == ours)
}

/// A string value's escapes (`\s \n \t \r \\`), per the Desktop Entry spec.
fn unescape(v: &str) -> String {
    let mut out = String::with_capacity(v.len());
    let mut c = v.chars();
    while let Some(ch) = c.next() {
        if ch != '\\' {
            out.push(ch);
            continue;
        }
        match c.next() {
            Some('s') => out.push(' '),
            Some('n') => out.push('\n'),
            Some('t') => out.push('\t'),
            Some('r') => out.push('\r'),
            Some(o) => out.push(o),
            None => out.push('\\'),
        }
    }
    out
}

/// `Exec`'s arguments (after [`unescape`]): split at blanks outside double quotes; inside them `\` escapes the next
/// character; `%%` is `%`.
fn exec_args(exec: &str) -> Vec<String> {
    let (mut args, mut cur, mut quoted, mut any) = (Vec::new(), String::new(), false, false);
    let mut c = exec.chars();
    while let Some(ch) = c.next() {
        match ch {
            '"' => {
                quoted = !quoted;
                any = true;
            }
            '\\' if quoted => cur.extend(c.next()),
            ' ' | '\t' | '\n' if !quoted => {
                if any || !cur.is_empty() {
                    args.push(std::mem::take(&mut cur).replace("%%", "%"));
                }
                any = false;
            }
            _ => cur.push(ch),
        }
    }
    if any || !cur.is_empty() {
        args.push(cur.replace("%%", "%"));
    }
    args
}

/// [`install`], unless an integrator already put this AppImage in the app menu: then Kiln's own marked entry goes
/// (someone else's `kiln-launcher.desktop` never does) and only the icons are kept up to date (the nxm and kiln://
/// handler entries name `Icon=kiln-launcher`).
pub fn apply(p: &Places, integration: &Integration, appimage: &Path, replace: bool) -> Result<Done> {
    if integration.find(appimage).is_none() {
        return install(p, appimage, replace);
    }
    p.check()?;
    icons(p)?;
    package_types(p, true)?;
    let removed = matches!(found(p), Found::Ours(_));
    if removed {
        // the integrator's entry opens the files now (its MimeType line); a default naming Kiln's gone entry goes
        defaults(p, false);
        let f = p.desktop_file();
        std::fs::remove_file(&f).map_err(kiln_manage::util::io_at(&f, "removing"))?;
        refresh_database("update-desktop-database", &p.data_home.join("applications"));
    }
    Ok(Done::Integrated { removed })
}

impl Integrator {
    /// What Settings names: `DESKTOPINTEGRATION=<value>` or the other entry's file.
    pub fn says(&self) -> String {
        match self {
            Integrator::Env(v) => format!("DESKTOPINTEGRATION={v}"),
            Integrator::Entry(f) => f.display().to_string(),
        }
    }
}

// ---------------------------------------------------------------- the player's choice

/// `<data>/state/desktop-entry.json`: there when the player turned the entry off (Settings). Absent: on.
#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Choice {
    format: u32,
    on: bool,
    at: String,
}

fn choice_path(d: &kiln_manage::paths::DataDirs) -> PathBuf {
    d.root.join("state").join("desktop-entry.json")
}

fn wanted(d: &kiln_manage::paths::DataDirs) -> bool {
    kiln_manage::util::read_json::<Choice>(&choice_path(d)).ok().flatten().is_none_or(|c| c.on)
}

/// What Settings shows: only for a launcher running as an AppImage on Linux.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct DesktopInfo {
    /// The player's choice (on unless turned off in Settings).
    pub on: bool,
    /// Kiln's entry is there and starts this AppImage.
    pub installed: bool,
    /// A `kiln-launcher.desktop` Kiln did not write is there; turning the switch on replaces it.
    pub foreign: bool,
    /// The entry's path.
    pub file: String,
    /// An AppImage integrator already put this AppImage in the app menu: Kiln adds no entry of its own.
    pub integrator: Option<String>,
}

pub fn info_at(p: &Places, appimage: &Path, on: bool, integrator: Option<&Integrator>) -> DesktopInfo {
    let f = found(p);
    let installed = matches!(&f, Found::Ours(t) if entry(appimage).is_ok_and(|e| &e == t));
    DesktopInfo { on, installed, foreign: f == Found::Foreign, file: p.desktop_file().display().to_string(), integrator: integrator.map(Integrator::says) }
}

/// The AppImage this launcher runs from (`$APPIMAGE`), on Linux.
fn appimage() -> Option<PathBuf> {
    if !cfg!(target_os = "linux") {
        return None;
    }
    std::env::var_os("APPIMAGE").filter(|a| !a.is_empty()).map(PathBuf::from)
}

/// Settings' state; none outside an AppImage.
pub fn info() -> Option<DesktopInfo> {
    let a = appimage()?;
    let on = crate::state::dirs().map(|d| wanted(&d)).unwrap_or(true);
    let p = Places::from_env();
    Some(info_at(&p, &a, on, Integration::from_env(&p).find(&a).as_ref()))
}

/// Every start (after the data folder is found): the entry is written or brought up to date, unless the player
/// turned it off. A start of the deb or the rpm (Linux, not an AppImage) only removes the package types' XML an
/// AppImage of Kiln's left in the home folder ([`package_types_left_behind`]); elsewhere a start does nothing.
pub fn start() {
    let Some(a) = appimage() else {
        if cfg!(target_os = "linux") {
            package_start();
        }
        return;
    };
    let Ok(d) = crate::state::dirs() else { return };
    if !wanted(&d) {
        return;
    }
    let p = Places::from_env();
    let line = match apply(&p, &Integration::from_env(&p), &a, false) {
        Ok(Done::Nothing) => return,
        Ok(Done::Written) => format!("app menu entry and icons written ({}, starts {})", p.desktop_file().display(), a.display()),
        Ok(Done::Updated) => format!("app menu entry brought up to date: it starts {}", a.display()),
        Ok(Done::Foreign) => format!("{} is not Kiln's: left as it is (Settings, Appearance replaces it)", p.desktop_file().display()),
        Ok(Done::Integrated { removed: false }) => return,
        Ok(Done::Integrated { removed: true }) => format!(
            "an AppImage integrator (Gear Lever, AppImageLauncher) already put this AppImage in the app menu: Kiln's own entry removed ({})",
            p.desktop_file().display()
        ),
        Err(e) => format!("app menu entry not written: {}", e.message),
    };
    crate::commands::app::launcher_log("desktop", &line);
}

fn package_start() {
    let p = Places::from_env();
    let path = p.data_home.join(PACKAGE_TYPES_XML);
    let line = match package_types_left_behind(&p, &xdg_data_dirs(std::env::var_os("XDG_DATA_DIRS").as_deref())) {
        Ok(false) => return,
        Ok(true) => format!("{}: an AppImage's file types removed, the package's apply", path.display()),
        Err(e) => format!("{}: an AppImage's file types left as they are: {}", path.display(), e.message),
    };
    crate::commands::app::launcher_log("desktop", &line);
}

/// Settings, "Kiln Launcher in the app menu": on writes the entry (replacing someone else's `kiln-launcher.desktop`),
/// off removes Kiln's entry and icons; the choice is kept for the next starts.
pub fn set(on: bool) -> Result<DesktopInfo> {
    let a = appimage().ok_or_else(|| Error::new(ErrorCode::Unsupported, "Only the Linux AppImage adds itself to the app menu: a package (deb, rpm) brings its own entry."))?;
    let d = crate::state::dirs()?;
    let p = Places::from_env();
    let integration = Integration::from_env(&p);
    if on {
        apply(&p, &integration, &a, true)?;
        let _ = std::fs::remove_file(choice_path(&d));
    } else {
        remove(&p)?;
        kiln_manage::util::write_json_atomic(&choice_path(&d), &Choice { format: 1, on: false, at: kiln_manage::util::now_rfc3339() })?;
    }
    crate::commands::app::launcher_log("desktop", &format!("Settings: app menu entry {}", if on { "on" } else { "off" }));
    Ok(info_at(&p, &a, on, integration.find(&a).as_ref()))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The package-types XML 0.2.0-dev.32.23 wrote, byte for byte (`git show v0.2.0-dev.32.23:launcher/src-tauri/linux/
    /// io.frostdev.kiln.packages.xml`): no comment, no fallback icon. A copy of its own, not derived from today's XML.
    const SHIPPED_DEV32_23: &str = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n  <mime-type type=\"application/vnd.kiln.mod+zip\">\n    <sub-class-of type=\"application/zip\"/>\n    <glob pattern=\"*.kiln\"/>\n  </mime-type>\n  <mime-type type=\"application/vnd.kiln.pack+zip\">\n    <sub-class-of type=\"application/zip\"/>\n    <glob pattern=\"*.kilnpack\"/>\n  </mime-type>\n</mime-info>\n";
    /// 0.2.0-dev.32.24's, byte for byte: package-x-generic, which GTK drew from Adwaita instead of Kiln's icon.
    const SHIPPED_DEV32_24: &str = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n  <mime-type type=\"application/vnd.kiln.mod+zip\">\n    <comment>Kiln mod</comment>\n    <sub-class-of type=\"application/zip\"/>\n    <generic-icon name=\"package-x-generic\"/>\n    <glob pattern=\"*.kiln\"/>\n  </mime-type>\n  <mime-type type=\"application/vnd.kiln.pack+zip\">\n    <comment>Crucible modpack</comment>\n    <sub-class-of type=\"application/zip\"/>\n    <generic-icon name=\"package-x-generic\"/>\n    <glob pattern=\"*.kilnpack\"/>\n  </mime-type>\n</mime-info>\n";

    /// A temporary home with its ~/.local/share (never the real one).
    fn places(name: &str) -> (PathBuf, Places) {
        let root = std::env::temp_dir().join(format!("kiln-desktop-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let p = Places { home: root.clone(), data_home: root.join(".local/share"), config_home: root.join(".config") };
        assert!(p.check().is_ok());
        (root, p)
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn the_entry_starts_the_appimage_with_kilns_icon_and_window_class() {
        let e = entry(Path::new("/home/player/Apps/Kiln Launcher_0.2.0_amd64.AppImage")).unwrap();
        assert!(e.starts_with("[Desktop Entry]\n"), "{e}");
        for line in [
            "Type=Application",
            "Name=Kiln Launcher",
            "Exec=\"/home/player/Apps/Kiln Launcher_0.2.0_amd64.AppImage\" %f",
            "MimeType=application/vnd.kiln.mod+zip;application/vnd.kiln.pack+zip;",
            "TryExec=/home/player/Apps/Kiln Launcher_0.2.0_amd64.AppImage",
            "Icon=kiln-launcher",
            "StartupWMClass=kiln-launcher",
            "Categories=Game;",
            "Terminal=false",
            MARK,
        ] {
            assert!(e.lines().any(|l| l == line), "{line} missing in\n{e}");
        }
        // the Exec rules: quoted, $ ` " \ escaped, % doubled; TryExec only escapes the backslash
        let odd = entry(Path::new("/home/p/$x `y` \"z\" 100%\\a.AppImage")).unwrap();
        assert!(odd.contains("Exec=\"/home/p/\\\\$x \\\\`y\\\\` \\\\\"z\\\\\" 100%%\\\\\\\\a.AppImage\" %f\n"), "{odd}");
        assert!(odd.contains("TryExec=/home/p/$x `y` \"z\" 100%\\\\a.AppImage\n"), "{odd}");
        assert!(entry(Path::new("relative.AppImage")).is_err());
        assert!(entry(Path::new("/home/p/a\nExec=evil.AppImage")).is_err());
        // the window's app id is the entry's name and its StartupWMClass
        assert_eq!(DESKTOP_ID, format!("{APP_ID}.desktop"));
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn writes_the_entry_and_every_icon_then_nothing_until_the_appimage_moves() {
        let (root, p) = places("install");
        let a = Path::new("/home/player/Kiln.AppImage");
        assert_eq!(install(&p, a, false).unwrap(), Done::Written);
        let text = std::fs::read_to_string(p.desktop_file()).unwrap();
        assert_eq!(text, entry(a).unwrap());
        let types = std::fs::read_to_string(p.data_home.join("mime/packages/io.frostdev.kiln.packages.xml")).unwrap();
        for (mime, ext) in [("mod", "kiln"), ("pack", "kilnpack")] {
            assert!(types.contains(&format!("application/vnd.kiln.{mime}+zip")) && types.contains(&format!("*.{ext}\"")));
        }
        // the spec's checker, where it is installed (desktop-file-utils)
        if let Some(v) = kiln_manage::util::which("desktop-file-validate") {
            let out = std::process::Command::new(v).arg(p.desktop_file()).output().unwrap();
            assert!(out.status.success() && out.stdout.is_empty(), "{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
        }
        assert_eq!(p.desktop_file(), p.data_home.join("applications/kiln-launcher.desktop"));
        for s in [16, 24, 32, 48, 64, 128, 256, 512] {
            let f = p.data_home.join(format!("icons/hicolor/{s}x{s}/apps/kiln-launcher.png"));
            assert_eq!(png_size(&std::fs::read(&f).unwrap()), Some((s, s)), "{}", f.display());
        }
        assert!(std::fs::read(p.data_home.join("icons/hicolor/scalable/apps/kiln-launcher.svg")).unwrap().starts_with(b"<svg"));
        // the package types' own file icons, under the names file managers look up
        for name in ["application-vnd.kiln.mod+zip", "application-vnd.kiln.pack+zip"] {
            for s in [16, 24, 32, 48, 64, 128, 256, 512] {
                let f = p.data_home.join(format!("icons/hicolor/{s}x{s}/mimetypes/{name}.png"));
                assert_eq!(png_size(&std::fs::read(&f).unwrap()), Some((s, s)), "{}", f.display());
            }
            assert!(std::fs::read(p.data_home.join(format!("icons/hicolor/scalable/mimetypes/{name}.svg"))).unwrap().starts_with(b"<svg"));
        }
        // Kiln's entry opens them (no default was set before)
        let defaults = std::fs::read_to_string(p.config_home.join("mimeapps.list")).unwrap();
        assert_eq!(defaults, "[Default Applications]\n# X-Kiln-Package-Default=application/vnd.kiln.mod+zip\napplication/vnd.kiln.mod+zip=kiln-launcher.desktop;\n# X-Kiln-Package-Default=application/vnd.kiln.pack+zip\napplication/vnd.kiln.pack+zip=kiln-launcher.desktop;\n");
        // shared-mime-info's own compiler accepts the XML and maps both extensions (where it is installed)
        if kiln_manage::util::which("update-mime-database").is_some() {
            let globs = std::fs::read_to_string(p.data_home.join("mime/globs2")).unwrap();
            assert!(globs.contains("application/vnd.kiln.mod+zip:*.kiln\n") && globs.contains("application/vnd.kiln.pack+zip:*.kilnpack\n"), "{globs}");
            // each type's fallback icon is its own: no generic name a theme (Adwaita) has can win over Kiln's icon
            let icons = std::fs::read_to_string(p.data_home.join("mime/generic-icons")).unwrap();
            for t in FILE_TYPES {
                assert!(icons.contains(&format!("{}:{}\n", t.mime, t.icon_name())), "{icons}");
            }
        }
        assert_eq!(info_at(&p, a, true, None), DesktopInfo { on: true, installed: true, foreign: false, file: p.desktop_file().display().to_string(), integrator: None });
        // a second start: nothing to write
        assert_eq!(install(&p, a, false).unwrap(), Done::Nothing);
        // the AppImage moved: the entry follows it
        let moved = Path::new("/home/player/Games/Kiln.AppImage");
        assert!(!info_at(&p, moved, true, None).installed);
        assert_eq!(install(&p, moved, false).unwrap(), Done::Updated);
        assert_eq!(std::fs::read_to_string(p.desktop_file()).unwrap(), entry(moved).unwrap());
        // an icon deleted by hand comes back
        std::fs::remove_file(p.data_home.join("icons/hicolor/48x48/apps/kiln-launcher.png")).unwrap();
        assert_eq!(install(&p, moved, false).unwrap(), Done::Updated);
        // Only the entry and the desktop database tool's persistent caches, never staging files.
        let left: Vec<_> = std::fs::read_dir(p.data_home.join("applications")).unwrap().flatten().map(|e| e.file_name()).filter(|f| f != "mimeinfo.cache" && f != "intent.cache").collect();
        assert_eq!(left, vec![std::ffi::OsString::from(DESKTOP_ID)]);
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn an_older_launchers_package_types_are_brought_up_to_date_and_icons_follow_new_bytes() {
        let (root, p) = places("types-update");
        let a = Path::new("/home/player/Kiln.AppImage");
        let xml = p.data_home.join("mime/packages/io.frostdev.kiln.packages.xml");
        write(&xml, SHIPPED_DEV32_23);
        assert_eq!(install(&p, a, false).unwrap(), Done::Written);
        assert_eq!(std::fs::read(&xml).unwrap(), PACKAGE_TYPES);
        assert_eq!(install(&p, a, false).unwrap(), Done::Nothing);
        let dev32_24 = SHIPPED_DEV32_24;
        std::fs::write(&xml, dev32_24).unwrap();
        assert_eq!(install(&p, a, false).unwrap(), Done::Updated);
        assert_eq!(std::fs::read(&xml).unwrap(), PACKAGE_TYPES);
        std::fs::write(&xml, dev32_24).unwrap();
        remove(&p).unwrap();
        assert!(!xml.exists(), "switching the entry off removes an older launcher's XML too");
        assert_eq!(install(&p, a, false).unwrap(), Done::Written);
        // an older icon (another version's drawing) is replaced: the start after an update shows the new one
        let icon = p.data_home.join("icons/hicolor/48x48/mimetypes/application-vnd.kiln.pack+zip.png");
        std::fs::write(&icon, b"older drawing").unwrap();
        assert_eq!(install(&p, a, false).unwrap(), Done::Updated);
        assert_eq!(std::fs::read(&icon).unwrap(), FILE_TYPES[1].pngs[3].1);
        // someone else's XML under that name is never touched
        std::fs::write(&xml, "<mime-info/>").unwrap();
        assert_eq!(install(&p, a, false).unwrap(), Done::Nothing);
        remove(&p).unwrap();
        assert_eq!(std::fs::read_to_string(&xml).unwrap(), "<mime-info/>");
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (XDG folders): no such paths on Windows
    #[test]
    fn a_package_start_removes_only_the_types_xml_a_kiln_appimage_left_in_home() {
        let (root, p) = places("package-start");
        let system = root.join("usr/share");
        let dirs = [root.join("usr/local/share"), system.clone()];
        let xml = p.data_home.join("mime/packages/io.frostdev.kiln.packages.xml");
        let package_xml = system.join("mime/packages/io.frostdev.kiln.packages.xml");
        let current = std::str::from_utf8(PACKAGE_TYPES).unwrap();
        // no package's copy (a portable or development build): the home folder's is the only one, so it stays
        write(&xml, SHIPPED_DEV32_24);
        assert!(!package_types_left_behind(&p, &dirs).unwrap());
        assert_eq!(std::fs::read_to_string(&xml).unwrap(), SHIPPED_DEV32_24);
        // the deb's or rpm's copy is there: each version an AppImage of Kiln's wrote goes, and the user's MIME
        // database is rebuilt without it (it came first, so 32.24's package-x-generic kept Adwaita's icon)
        write(&package_xml, current);
        let tool = kiln_manage::util::which("update-mime-database").is_some();
        for v in [SHIPPED_DEV32_23, SHIPPED_DEV32_24, current] {
            write(&xml, v);
            if tool {
                refresh_database("update-mime-database", &p.data_home.join("mime"));
                assert!(std::fs::read_to_string(p.data_home.join("mime/globs2")).unwrap().contains("vnd.kiln.mod+zip"));
            }
            assert!(package_types_left_behind(&p, &dirs).unwrap(), "{v}");
            assert!(!xml.exists(), "{v}");
            if tool {
                assert!(!std::fs::read_to_string(p.data_home.join("mime/globs2")).unwrap().contains("vnd.kiln"), "{v}");
            }
        }
        // nothing there: nothing to do
        assert!(!package_types_left_behind(&p, &dirs).unwrap());
        // a player's own file under that name stays, even one that differs from Kiln's only in spacing
        for own in [SHIPPED_DEV32_24.replace("    ", "\t"), SHIPPED_DEV32_24.replace("package-x-generic", "my-icon"), "<mime-info/>".to_string()] {
            write(&xml, &own);
            assert!(!package_types_left_behind(&p, &dirs).unwrap(), "{own}");
            assert_eq!(std::fs::read_to_string(&xml).unwrap(), own);
        }
        // the data home listed in XDG_DATA_DIRS is not a package's copy
        std::fs::remove_file(&package_xml).unwrap();
        write(&xml, SHIPPED_DEV32_24);
        std::os::unix::fs::symlink(&p.data_home, root.join("alias")).unwrap();
        assert!(!package_types_left_behind(&p, &[p.data_home.clone(), root.join(".local/share/"), root.join("alias"), system.clone()]).unwrap());
        assert!(xml.exists());
        write(&package_xml, current);
        // never through a link: a linked mime folder is refused and the file it leads to stays
        let outside = root.join("outside");
        write(&outside.join("packages/io.frostdev.kiln.packages.xml"), SHIPPED_DEV32_24);
        std::fs::remove_dir_all(p.data_home.join("mime")).unwrap();
        std::os::unix::fs::symlink(&outside, p.data_home.join("mime")).unwrap();
        assert!(package_types_left_behind(&p, &dirs).is_err());
        assert_eq!(std::fs::read_to_string(outside.join("packages/io.frostdev.kiln.packages.xml")).unwrap(), SHIPPED_DEV32_24);
        // nor outside the home folder (an odd XDG_DATA_HOME)
        let odd = Places { home: root.join("home"), data_home: root.join("elsewhere"), config_home: root.join("home/.config") };
        write(&odd.data_home.join("mime/packages/io.frostdev.kiln.packages.xml"), SHIPPED_DEV32_24);
        assert!(package_types_left_behind(&odd, &dirs).is_err());
        assert!(odd.data_home.join("mime/packages/io.frostdev.kiln.packages.xml").exists());
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn kiln_becomes_the_default_only_where_the_player_chose_nothing() {
        // nothing yet: the group is made
        assert_eq!(defaults_text("", true).unwrap(), "[Default Applications]\n# X-Kiln-Package-Default=application/vnd.kiln.mod+zip\napplication/vnd.kiln.mod+zip=kiln-launcher.desktop;\n# X-Kiln-Package-Default=application/vnd.kiln.pack+zip\napplication/vnd.kiln.pack+zip=kiln-launcher.desktop;\n");
        // into the existing group, before the next one; other lines and groups stay
        let list = "[Added Associations]\nimage/png=feh.desktop;\n\n[Default Applications]\ntext/plain=nvim.desktop;\n\n[Removed Associations]\n";
        let added = defaults_text(list, true).unwrap();
        assert_eq!(added, "[Added Associations]\nimage/png=feh.desktop;\n\n[Default Applications]\ntext/plain=nvim.desktop;\n# X-Kiln-Package-Default=application/vnd.kiln.mod+zip\napplication/vnd.kiln.mod+zip=kiln-launcher.desktop;\n# X-Kiln-Package-Default=application/vnd.kiln.pack+zip\napplication/vnd.kiln.pack+zip=kiln-launcher.desktop;\n\n[Removed Associations]\n");
        assert_eq!(defaults_text(&added, true), None, "idempotent");
        // a type the player gave another program stays theirs; only the other one is added
        let theirs = "[Default Applications]\napplication/vnd.kiln.mod+zip=org.gnome.FileRoller.desktop;\n";
        assert_eq!(defaults_text(theirs, true).unwrap(), "[Default Applications]\napplication/vnd.kiln.mod+zip=org.gnome.FileRoller.desktop;\n# X-Kiln-Package-Default=application/vnd.kiln.pack+zip\napplication/vnd.kiln.pack+zip=kiln-launcher.desktop;\n");
        // the same key in another group is not a default
        assert!(defaults_text("[Added Associations]\napplication/vnd.kiln.mod+zip=x.desktop;\n", true).unwrap().contains("[Default Applications]\n# X-Kiln-Package-Default=application/vnd.kiln.mod+zip\napplication/vnd.kiln.mod+zip=kiln-launcher.desktop;"));
        // removing takes Kiln's lines only
        assert_eq!(defaults_text(&added, false).unwrap(), list);
        assert_eq!(defaults_text(theirs, false), None);
        assert_eq!(defaults_text("", false), None);
    }

    #[cfg(unix)]
    #[test]
    fn registration_never_follows_linked_data_folders() {
        use std::os::unix::fs::symlink;
        for part in [".local/share", ".local/share/icons", ".local/share/applications", ".local/share/mime"] {
            let (root, p) = places(&format!("linked-{}", part.replace('/', "-")));
            let outside = root.join("outside-xdg");
            std::fs::create_dir_all(&outside).unwrap();
            let link = root.join(part);
            std::fs::create_dir_all(link.parent().unwrap()).unwrap();
            symlink(&outside, &link).unwrap();
            assert!(install(&p, Path::new("/apps/Kiln.AppImage"), false).is_err(), "followed {part}");
            assert_eq!(std::fs::read_dir(&outside).unwrap().count(), 0, "wrote through {part}");
            assert!(remove(&p).is_err(), "removal followed {part}");
            std::fs::remove_dir_all(root).unwrap();
        }
    }

    #[test]
    fn removal_preserves_resources_and_defaults_it_did_not_add() {
        let (root, p) = places("foreign-resources");
        let xml = p.data_home.join("mime/packages/io.frostdev.kiln.packages.xml");
        let foreign = "<mime-info><mime-type type=\"application/vnd.kiln.mod+zip\"><comment>Custom player definition</comment></mime-type></mime-info>";
        write(&xml, foreign);
        let list = format!("[Default Applications]\n{}={DESKTOP_ID};\n", FILE_TYPES[0].mime);
        write(&p.config_home.join("mimeapps.list"), &list);
        install(&p, Path::new("/apps/Kiln.AppImage"), false).unwrap();
        assert_eq!(std::fs::read_to_string(&xml).unwrap(), foreign);
        let icon = p.icons()[0].0.clone();
        std::fs::write(&icon, b"player replacement").unwrap();
        remove(&p).unwrap();
        assert_eq!(std::fs::read_to_string(&xml).unwrap(), foreign);
        assert_eq!(std::fs::read(&icon).unwrap(), b"player replacement");
        assert_eq!(std::fs::read_to_string(p.config_home.join("mimeapps.list")).unwrap(), list);
        std::fs::remove_dir_all(root).unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn cache_tools_are_resolved_in_the_host_path_and_fail_nonfatally() {
        use std::os::unix::fs::PermissionsExt;
        const CHILD: &str = "KILN_TEST_DESKTOP_CACHE";
        if let Some(root) = std::env::var_os(CHILD) {
            let root = PathBuf::from(root);
            refresh_database("kiln-cache-test", &root);
            assert_eq!(std::fs::read_to_string(root.join("tool-used")).unwrap(), "host\n");
            refresh_database("kiln-cache-test-does-not-exist", &root);
            return;
        }
        let (root, _) = places("cache-host");
        let image = root.join("image");
        for (bin, output) in [(image.join("usr/bin"), "image"), (root.join("host-bin"), "host")] {
            let tool = bin.join("kiln-cache-test");
            write(&tool, &format!("#!/bin/sh\nprintf '{output}\\n' > \"$1/tool-used\"\nexit 1\n"));
            std::fs::set_permissions(tool, std::fs::Permissions::from_mode(0o755)).unwrap();
        }
        let result = std::process::Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "desktop::tests::cache_tools_are_resolved_in_the_host_path_and_fail_nonfatally", "--nocapture"])
            .env(CHILD, &root).env("APPDIR", &image)
            .env("PATH", std::env::join_paths([image.join("usr/bin"), root.join("host-bin")]).unwrap())
            .output().unwrap();
        assert!(result.status.success(), "{}{}", String::from_utf8_lossy(&result.stdout), String::from_utf8_lossy(&result.stderr));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn desktop_specific_and_system_default_sources_are_preserved() {
        let (root, _) = places("default-sources");
        let sources: Vec<_> = ["kde-mimeapps.list", "etc/xdg/mimeapps.list", "usr/share/applications/mimeapps.list"]
            .map(|s| root.join(s)).into();
        for source in &sources {
            write(source, &format!("[Default Applications]\n{}=archive.desktop;\n", FILE_TYPES[0].mime));
            let reserved = reserved_defaults(std::slice::from_ref(source));
            assert_eq!(reserved, [FILE_TYPES[0].mime]);
            let changed = defaults_text_reserved("", true, &reserved).unwrap();
            assert!(!changed.contains(FILE_TYPES[0].mime));
            assert_eq!(defaults_text_reserved(&changed, true, &reserved), None);
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_default_from_the_legacy_xdg_location_is_not_overridden() {
        let (root, p) = places("inherited-default");
        write(&p.data_home.join("applications/mimeapps.list"), &format!("[Default Applications]\n{}=archive.desktop;\n", FILE_TYPES[0].mime));
        defaults(&p, true);
        let text = std::fs::read_to_string(p.config_home.join("mimeapps.list")).unwrap();
        assert!(!text.contains(FILE_TYPES[0].mime), "overrode the legacy user default: {text}");
        assert_eq!(defaults_text(&format!("[Default Applications]\n{}={DESKTOP_ID};\n", FILE_TYPES[0].mime), false), None, "a preexisting user choice of Kiln is not ours to remove");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn defaults_are_never_written_through_a_link_or_outside_home() {
        let (root, p) = places("defaults-link");
        let real = root.join("dotfiles/mimeapps.list");
        write(&real, "[Default Applications]\n");
        std::fs::create_dir_all(&p.config_home).unwrap();
        std::os::unix::fs::symlink(&real, p.config_home.join("mimeapps.list")).unwrap();
        assert!(!defaults(&p, true));
        assert_eq!(std::fs::read_to_string(&real).unwrap(), "[Default Applications]\n");
        let outside = Places { config_home: PathBuf::from("/etc/xdg"), ..p.clone() };
        assert!(!defaults(&outside, true));
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn someone_elses_entry_stays_unless_the_player_asks() {
        let (root, p) = places("foreign");
        let a = Path::new("/home/player/Kiln.AppImage");
        let theirs = "[Desktop Entry]\nType=Application\nName=Kiln Launcher\nExec=/home/player/kiln.AppImage --deck\n";
        std::fs::create_dir_all(p.desktop_file().parent().unwrap()).unwrap();
        std::fs::write(p.desktop_file(), theirs).unwrap();
        assert_eq!(found(&p), Found::Foreign);
        assert_eq!(install(&p, a, false).unwrap(), Done::Foreign);
        assert_eq!(std::fs::read_to_string(p.desktop_file()).unwrap(), theirs);
        assert!(info_at(&p, a, true, None).foreign);
        // removal leaves theirs too
        remove(&p).unwrap();
        assert_eq!(std::fs::read_to_string(p.desktop_file()).unwrap(), theirs);
        // the mark outside [Desktop Entry] does not count
        std::fs::write(p.desktop_file(), format!("[Desktop Action x]\n{MARK}\n[Desktop Entry]\nName=x\n")).unwrap();
        assert_eq!(found(&p), Found::Foreign);
        // the switch replaces it
        assert_eq!(install(&p, a, true).unwrap(), Done::Written);
        assert!(matches!(found(&p), Found::Ours(_)));
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn removal_takes_kilns_files_only() {
        let (root, p) = places("remove");
        let a = Path::new("/home/player/Kiln.AppImage");
        install(&p, a, false).unwrap();
        // another app's icon in the same folders stays
        let other = p.data_home.join("icons/hicolor/48x48/apps/other-app.png");
        std::fs::write(&other, b"x").unwrap();
        assert!(remove(&p).unwrap());
        assert_eq!(found(&p), Found::None);
        for (f, _) in p.icons() {
            assert!(!f.exists(), "{}", f.display());
        }
        assert!(!p.data_home.join("mime/packages/io.frostdev.kiln.packages.xml").exists());
        assert_eq!(std::fs::read_to_string(p.config_home.join("mimeapps.list")).unwrap(), "[Default Applications]\n");
        assert!(other.is_file());
        assert!(!remove(&p).unwrap(), "nothing left to remove");
        // without Kiln's entry, only icons with Kiln's bytes go
        let mine = p.data_home.join("icons/hicolor/32x32/apps/kiln-launcher.png");
        std::fs::write(&mine, ICONS[2].1).unwrap();
        let changed = p.data_home.join("icons/hicolor/64x64/apps/kiln-launcher.png");
        std::fs::create_dir_all(changed.parent().unwrap()).unwrap();
        std::fs::write(&changed, b"someone else's").unwrap();
        assert!(remove(&p).unwrap());
        assert!(!mine.exists() && changed.is_file());
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn never_a_system_folder() {
        for (home, d) in [("/home/p", "/usr/share"), ("/home/p", "/usr/local/share"), ("/home/p", "/etc"), ("/home/p", "/"),
            ("/home/p", "relative/share"), ("/home/p", "/home/p/../../usr/share"), ("/home/p", "/home/other/.local/share"),
            ("/", "/usr/share"), ("", "/usr/share"), ("relative", "relative/.local/share")] {
            let p = Places { home: PathBuf::from(home), data_home: PathBuf::from(d), config_home: PathBuf::from(home).join(".config") };
            assert!(p.check().is_err(), "{home} {d}");
            assert!(install(&p, Path::new("/home/p/K.AppImage"), true).is_err(), "{d}");
            assert!(remove(&p).is_err(), "{d}");
        }
        for (home, d) in [("/home/p", "/home/p/.local/share"), ("/var/home/p", "/var/home/p/.local/share"), ("/home/deck", "/home/deck/xdg")] {
            assert!(Places { home: PathBuf::from(home), data_home: PathBuf::from(d), config_home: PathBuf::from(home).join(".config") }.check().is_ok(), "{home} {d}");
        }
    }

    fn write(path: &Path, text: &str) {
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(path, text).unwrap();
    }

    fn apps(p: &Places) -> PathBuf {
        p.data_home.join("applications")
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn desktopintegration_set_means_no_entry_of_kilns_and_kilns_old_one_goes() {
        let (root, p) = places("integrator-env");
        let a = Path::new("/home/player/AppImages/kiln_launcher.appimage");
        // a start before Gear Lever: Kiln's entry
        assert_eq!(install(&p, a, false).unwrap(), Done::Written);
        let gear = Integration { env: Some("1".into()), dirs: vec![apps(&p)] };
        assert_eq!(gear.find(a), Some(Integrator::Env("1".into())));
        // AppImageLauncher's value, too
        assert_eq!(Integration { env: Some("AppImageLauncher".into()), dirs: vec![] }.find(a), Some(Integrator::Env("AppImageLauncher".into())));
        // started by the integrator: Kiln's entry goes, nothing new is written, the icons stay (the nxm and kiln://
        // handler entries name Icon=kiln-launcher)
        assert_eq!(apply(&p, &gear, a, false).unwrap(), Done::Integrated { removed: true });
        assert_eq!(found(&p), Found::None);
        for (f, _) in p.icons() {
            assert!(f.is_file(), "{}", f.display());
        }
        assert_eq!(apply(&p, &gear, a, false).unwrap(), Done::Integrated { removed: false });
        // the Settings switch too: no duplicate
        assert_eq!(apply(&p, &gear, a, true).unwrap(), Done::Integrated { removed: false });
        assert_eq!(found(&p), Found::None);
        let info = info_at(&p, a, true, gear.find(a).as_ref());
        assert!(!info.installed && info.integrator.as_deref() == Some("DESKTOPINTEGRATION=1"), "{info:?}");
        // empty, 0, false: nobody integrated it
        for v in ["", "0", "false", "no"] {
            assert_eq!(Integration { env: Some(v.into()), dirs: vec![apps(&p)] }.find(a), None, "{v:?}");
        }
        assert_eq!(apply(&p, &Integration { env: None, dirs: vec![apps(&p)] }, a, false).unwrap(), Done::Written);
        std::fs::remove_dir_all(&root).unwrap();
    }

    /// Gear Lever on Bazzite/Silverblue/Kinoite: /home is a link to /var/home, its entry names /var/home/..., the
    /// launcher's `$APPIMAGE` /home/...
    #[cfg(unix)]
    #[test]
    fn another_entry_for_the_same_appimage_through_a_linked_home_means_no_entry_of_kilns() {
        let (root, p) = places("integrator-entry");
        let real = root.join("var/home/player/AppImages/kiln_launcher.appimage");
        write(&real, "appimage");
        std::os::unix::fs::symlink(root.join("var/home"), root.join("home")).unwrap();
        let a = root.join("home/player/AppImages/kiln_launcher.appimage");
        assert!(a.is_file());
        let none = Integration { env: None, dirs: vec![apps(&p)] };
        // Kiln's own entry (and its NoDisplay link handlers) never count as another entry
        assert_eq!(install(&p, &a, false).unwrap(), Done::Written);
        write(&apps(&p).join("kiln-launcher-nxm.desktop"), &format!("[Desktop Entry]\nType=Application\nName=Kiln Launcher (Nexus Mods links)\nExec=\"{}\" --nxm %u\nNoDisplay=true\nMimeType=x-scheme-handler/nxm;\n", a.display()));
        write(&apps(&p).join("kiln-launcher-links.desktop"), &format!("[Desktop Entry]\nType=Application\nName=Kiln Launcher links\nExec=\"{}\" --link %u\nNoDisplay=true\nMimeType=x-scheme-handler/kiln;\n", a.display()));
        assert_eq!(none.find(&a), None);
        // Gear Lever's entry: env, the /var/home path quoted, a field code
        let gear = apps(&p).join("gearlever_kiln_launcher_b2a1c9.desktop");
        let gear_text = format!("[Desktop Entry]\nType=Application\nName=Kiln Launcher\nExec=env DESKTOPINTEGRATION=1 \"{}\" %U\nIcon=/var/home/player/.local/share/icons/kiln_launcher.png\n", real.display());
        write(&gear, &gear_text);
        assert_eq!(none.find(&a), Some(Integrator::Entry(gear.clone())));
        assert_eq!(apply(&p, &none, &a, false).unwrap(), Done::Integrated { removed: true });
        assert_eq!(found(&p), Found::None);
        // theirs and the handlers are never touched
        assert_eq!(std::fs::read_to_string(&gear).unwrap(), gear_text);
        assert!(apps(&p).join("kiln-launcher-nxm.desktop").is_file() && apps(&p).join("kiln-launcher-links.desktop").is_file());
        let info = info_at(&p, &a, true, none.find(&a).as_ref());
        assert_eq!(info.integrator.as_deref(), Some(gear.to_str().unwrap()));
        // TryExec alone, through the link, with the spec's escapes
        std::fs::remove_file(&gear).unwrap();
        let other = apps(&p).join("appimagekit_0123-Kiln_Launcher.desktop");
        write(&other, &format!("[Desktop Entry]\nType=Application\nName=Kiln\nExec=launch-it\nTryExec={}\n", a.display()));
        assert_eq!(none.find(&a), Some(Integrator::Entry(other.clone())));
        // in a subfolder of a system applications folder (desktop id vendor-name.desktop)
        std::fs::remove_file(&other).unwrap();
        let sys = root.join("usr/share/applications");
        let nested = sys.join("vendor/kiln.desktop");
        write(&nested, &format!("[Desktop Entry]\nType=Application\nName=Kiln\nExec='{}'\n", a.display()).replace('\'', "\""));
        let both = Integration { env: None, dirs: vec![apps(&p), sys.clone()] };
        assert_eq!(both.find(&a), Some(Integrator::Entry(nested.clone())));
        // hidden by the player's own vendor-kiln.desktop (Hidden=true deletes it per the spec): not in the menu
        write(&apps(&p).join("vendor-kiln.desktop"), "[Desktop Entry]\nType=Application\nName=Kiln\nHidden=true\n");
        assert_eq!(both.find(&a), None);
        std::fs::remove_file(apps(&p).join("vendor-kiln.desktop")).unwrap();
        // not counted: NoDisplay, Hidden, a Link, Exec only in an action group
        for text in [
            format!("[Desktop Entry]\nType=Application\nName=K\nExec={}\nNoDisplay=true\n", a.display()),
            format!("[Desktop Entry]\nType=Application\nName=K\nExec={}\nHidden=true\n", a.display()),
            format!("[Desktop Entry]\nType=Link\nName=K\nURL=file://{}\nExec={}\n", a.display(), a.display()),
            format!("[Desktop Entry]\nType=Application\nName=K\nExec=other-app\n[Desktop Action x]\nExec={}\n", a.display()),
        ] {
            write(&nested, &text);
            assert_eq!(both.find(&a), None, "{text}");
        }
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn an_entry_for_another_appimage_leaves_kilns_entry() {
        let (root, p) = places("integrator-other");
        let a = root.join("AppImages/kiln_launcher.appimage");
        write(&a, "appimage");
        let b = root.join("AppImages/kiln_launcher_old.appimage");
        write(&b, "older");
        write(&apps(&p).join("gearlever_kiln_launcher_old.desktop"), &format!("[Desktop Entry]\nType=Application\nName=Kiln Launcher (old)\nExec=env DESKTOPINTEGRATION=1 {} %U\nTryExec={}\n", b.display(), b.display()));
        // a name that only starts like it
        write(&apps(&p).join("prefix.desktop"), &format!("[Desktop Entry]\nType=Application\nName=x\nExec={}.bak\n", a.display()));
        let none = Integration { env: None, dirs: vec![apps(&p)] };
        assert_eq!(none.find(&a), None);
        assert_eq!(apply(&p, &none, &a, false).unwrap(), Done::Written);
        assert_eq!(apply(&p, &none, &a, false).unwrap(), Done::Nothing);
        assert!(matches!(found(&p), Found::Ours(_)));
        assert_eq!(info_at(&p, &a, true, none.find(&a).as_ref()).integrator, None);
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn someone_elses_kiln_launcher_desktop_is_never_removed_for_an_integrator() {
        let (root, p) = places("integrator-foreign");
        let a = Path::new("/home/player/AppImages/kiln_launcher.appimage");
        let theirs = "[Desktop Entry]\nType=Application\nName=Kiln Launcher\nExec=/home/player/AppImages/kiln_launcher.appimage\n";
        write(&p.desktop_file(), theirs);
        let gear = Integration { env: Some("1".into()), dirs: vec![apps(&p)] };
        assert_eq!(apply(&p, &gear, a, true).unwrap(), Done::Integrated { removed: false });
        assert_eq!(std::fs::read_to_string(p.desktop_file()).unwrap(), theirs);
        // that file starts this AppImage, but it is no integrator's entry: it has Kiln's own desktop id, so menus show it
        // in place of Kiln's (one entry either way). It stays someone else's file, as before #156: left as it is, and
        // Settings offers to replace it
        let none = Integration { env: None, dirs: vec![apps(&p)] };
        assert_eq!(none.find(a), None);
        assert_eq!(apply(&p, &none, a, false).unwrap(), Done::Foreign);
        assert_eq!(std::fs::read_to_string(p.desktop_file()).unwrap(), theirs);
        let info = info_at(&p, a, true, none.find(a).as_ref());
        assert!(info.foreign && info.integrator.is_none(), "{info:?}");
        // the same id in a system folder (a package's) is shadowed by the user's file: not another entry either
        std::fs::remove_file(p.desktop_file()).unwrap();
        let sys = root.join("usr/share/applications");
        write(&sys.join(DESKTOP_ID), theirs);
        let both = Integration { env: None, dirs: vec![apps(&p), sys] };
        assert_eq!(both.find(a), None);
        assert_eq!(apply(&p, &both, a, false).unwrap(), Done::Written);
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)] // Unix paths and the Linux desktop (an AppImage, XDG folders): no such paths on Windows
    #[test]
    fn the_applications_folders_follow_xdg_data_dirs() {
        let home = Path::new("/home/p/.local/share");
        assert_eq!(Integration::dirs_for(home, None), vec![home.join("applications"), PathBuf::from("/usr/local/share/applications"), PathBuf::from("/usr/share/applications")]);
        assert_eq!(Integration::dirs_for(home, Some(std::ffi::OsStr::new(""))), Integration::dirs_for(home, None));
        assert_eq!(Integration::dirs_for(home, Some(std::ffi::OsStr::new("/var/lib/flatpak/exports/share:relative::/usr/share/"))),
            vec![home.join("applications"), PathBuf::from("/var/lib/flatpak/exports/share/applications"), PathBuf::from("/usr/share/applications")]);
    }

    /// Width and height from a PNG's IHDR.
    fn png_size(b: &[u8]) -> Option<(u32, u32)> {
        (b.len() > 24 && b.starts_with(b"\x89PNG\r\n\x1a\n") && &b[12..16] == b"IHDR")
            .then(|| (u32::from_be_bytes(b[16..20].try_into().unwrap()), u32::from_be_bytes(b[20..24].try_into().unwrap())))
    }

    #[test]
    fn the_bundles_icons_are_the_sizes_their_names_say() {
        for (s, b) in ICONS {
            assert_eq!(png_size(b), Some((*s, *s)), "{s} px");
        }
        let conf: serde_json::Value = serde_json::from_str(include_str!("../tauri.conf.json")).unwrap();
        let list: Vec<&str> = conf["bundle"]["icon"].as_array().unwrap().iter().map(|v| v.as_str().unwrap()).collect();
        let dir = Path::new(env!("CARGO_MANIFEST_DIR"));
        let mut sizes = vec![];
        for f in list.iter().filter(|f| f.ends_with(".png")) {
            let (w, h) = png_size(&std::fs::read(dir.join(f)).unwrap()).unwrap();
            assert_eq!(w, h, "{f}");
            // Tauri puts an "@2x" file in a hicolor/<w>x<h>@2 folder no theme reads
            assert!(!f.contains("@2x"), "{f}");
            sizes.push(w);
        }
        // Tauri makes the first PNG the Linux window icon (X11 _NET_WM_ICON, GNOME without an entry)
        assert_eq!(sizes.first(), Some(&256), "{list:?}");
        sizes.sort();
        assert_eq!(sizes, vec![16, 24, 32, 48, 64, 128, 256, 512]);
        assert!(list.contains(&"icons/icon.ico"));
        assert_eq!(conf["bundle"]["linux"]["deb"]["files"]["/usr/share/icons/hicolor/scalable/apps/kiln-launcher.svg"], "icons/icon.svg");
        assert_eq!(conf["bundle"]["linux"]["rpm"]["files"]["/usr/share/icons/hicolor/scalable/apps/kiln-launcher.svg"], "icons/icon.svg");
        // Tauri's deb and rpm entry: Icon= and StartupWMClass= are the main binary's name, the window's app id
        assert_eq!(conf["mainBinaryName"], APP_ID);
        // the NSIS shortcuts' AppUserModelID is the identifier
        assert_eq!(conf["identifier"], WINDOWS_APP_ID);
    }

    /// The deb (and rpm) ship what the AppImage registers at its start: the XML, every file icon, and an entry that
    /// takes the file (`%f`) for both types. Tauri's own entry had no field code, so a double-click started the
    /// launcher without the file; the AppImage's embedded entry (what Gear Lever and AppImageLauncher copy) uses the
    /// same template.
    #[test]
    fn the_packages_ship_the_types_icons_and_an_entry_that_takes_the_file() {
        let dir = Path::new(env!("CARGO_MANIFEST_DIR"));
        let conf: serde_json::Value = serde_json::from_str(include_str!("../tauri.conf.json")).unwrap();
        let assoc = conf["bundle"]["fileAssociations"].as_array().unwrap();
        let mimes: Vec<&str> = assoc.iter().map(|a| a["mimeType"].as_str().unwrap()).collect();
        assert_eq!(mimes, FILE_TYPES.iter().map(|t| t.mime).collect::<Vec<_>>());
        let xml = std::str::from_utf8(PACKAGE_TYPES).unwrap();
        for (a, comment) in assoc.iter().zip(["Kiln mod", "Crucible modpack"]) {
            let ext = a["ext"][0].as_str().unwrap();
            let mime = a["mimeType"].as_str().unwrap();
            assert_eq!(a["description"], comment, "the Windows file type's name");
            let block = xml.split("<mime-type ").find(|b| b.starts_with(&format!("type=\"{mime}\""))).unwrap();
            // the fallback icon is the type's own icon (linux/test_icon_lookup.py: GTK draws Adwaita's otherwise)
            let own = format!("<generic-icon name=\"{}\"/>", mime.replace('/', "-"));
            for want in [format!("<glob pattern=\"*.{ext}\"/>"), format!("<comment>{comment}</comment>"), "<sub-class-of type=\"application/zip\"/>".into(), own] {
                assert!(block.contains(&want), "{want} in {block}");
            }
        }
        for pkg in ["deb", "rpm"] {
            let files = conf["bundle"]["linux"][pkg]["files"].as_object().unwrap();
            assert_eq!(files["/usr/share/mime/packages/io.frostdev.kiln.packages.xml"], "linux/io.frostdev.kiln.packages.xml");
            for t in FILE_TYPES {
                let name = t.icon_name();
                for (s, bytes) in t.pngs {
                    let src = files[&format!("/usr/share/icons/hicolor/{s}x{s}/mimetypes/{name}.png")].as_str().unwrap_or_else(|| panic!("{pkg} {name} {s}"));
                    assert_eq!(std::fs::read(dir.join(src)).unwrap(), *bytes, "{src}");
                }
                let svg = files[&format!("/usr/share/icons/hicolor/scalable/mimetypes/{name}.svg")].as_str().unwrap();
                assert_eq!(std::fs::read(dir.join(svg)).unwrap(), t.svg);
            }
            assert_eq!(conf["bundle"]["linux"][pkg]["desktopTemplate"], "linux/kiln-launcher.desktop.hbs");
        }
        // the template as Tauri fills it ({{#if}} blocks kept, as with the values the deb has)
        let tpl = std::fs::read_to_string(dir.join("linux/kiln-launcher.desktop.hbs")).unwrap();
        let mut text = String::new();
        for l in tpl.lines().filter(|l| !l.starts_with("{{#if") && !l.starts_with("{{/if")) {
            text += &l.replace("{{categories}}", "Game;").replace("{{comment}}", "Mods for Enshrouded").replace("{{exec}}", APP_ID).replace("{{icon}}", APP_ID)
                .replace("{{name}}", "Kiln Launcher").replace("{{mime_type}}", &mimes.join(";"));
            text.push('\n');
        }
        assert!(!text.contains("{{"), "{text}");
        for line in ["Exec=kiln-launcher %f", "StartupWMClass=kiln-launcher", "Icon=kiln-launcher", "Type=Application",
            "MimeType=application/vnd.kiln.mod+zip;application/vnd.kiln.pack+zip;"] {
            assert!(text.lines().any(|l| l == line), "{line} missing in\n{text}");
        }
        if let Some(v) = kiln_manage::util::which("desktop-file-validate") {
            let f = std::env::temp_dir().join(format!("kiln-launcher-deb-{}.desktop", std::process::id()));
            std::fs::write(&f, &text).unwrap();
            let out = std::process::Command::new(v).arg(&f).output().unwrap();
            let _ = std::fs::remove_file(&f);
            assert!(out.status.success() && out.stdout.is_empty(), "{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
        }
    }

    /// The Windows installer (nsis/hooks.nsh over Tauri's own association): each package type's ProgID (Tauri's: the
    /// association's name) gets its own installed .ico, the extension lists that ProgID, Explorer is told after
    /// install and uninstall, and the player's own choice (UserChoice) is never written.
    #[test]
    fn the_installer_gives_each_package_type_its_own_icon() {
        let dir = Path::new(env!("CARGO_MANIFEST_DIR"));
        let conf: serde_json::Value = serde_json::from_str(include_str!("../tauri.conf.json")).unwrap();
        assert_eq!(conf["bundle"]["windows"]["nsis"]["installerHooks"], "nsis/hooks.nsh");
        let hooks = std::fs::read_to_string(dir.join("nsis/hooks.nsh")).unwrap();
        let define = |name: &str| -> String {
            let l = hooks.lines().find(|l| l.starts_with(&format!("!define {name} "))).unwrap_or_else(|| panic!("{name}"));
            l.split_once(' ').unwrap().1.split_once(' ').unwrap().1.trim_matches('"').to_owned()
        };
        let body = |m: &str| -> String {
            let start = hooks.find(&format!("!macro {m}")).unwrap_or_else(|| panic!("{m}"));
            hooks[start..].split("!macroend").next().unwrap().to_owned()
        };
        assert_eq!(define("KILN_FILETYPE_ICONS"), "${__FILEDIR__}/../icons/filetypes");
        let post = body("NSIS_HOOK_POSTINSTALL");
        let un = body("NSIS_HOOK_POSTUNINSTALL");
        for (a, (progid, ico)) in conf["bundle"]["fileAssociations"].as_array().unwrap().iter().zip([("KILN_MOD_PROGID", "kiln-mod.ico"), ("KILN_PACK_PROGID", "kiln-pack.ico")]) {
            let ext = a["ext"][0].as_str().unwrap();
            // Tauri's APP_ASSOCIATE names the ProgID after the association
            assert_eq!(define(progid), a["name"].as_str().unwrap());
            assert!(post.contains(&format!("File \"${{KILN_FILETYPE_ICONS}}/{ico}\"")));
            assert!(un.contains(&format!("Delete \"$INSTDIR\\filetypes\\{ico}\"")));
            let register = body("APP_ASSOCIATE ");
            assert!(register.contains(&format!("StrCpy $R3 \"$\\\"$INSTDIR\\filetypes\\{ico}$\\\",0\"")));
            assert!(register.contains(a["mimeType"].as_str().unwrap()));
            assert!(register.contains("WriteRegStr SHCTX \"Software\\Classes\\${FILECLASS}\\DefaultIcon\" \"\" \"$R3\""));
            assert!(hooks.contains("!macroundef APP_ASSOCIATE") && hooks.contains("!macroundef APP_UNASSOCIATE"));
            assert!(["kiln", "kilnpack"].contains(&ext));
            // Registry transitions (updates, foreign choices and legacy backups) are exercised by
            // nsis/test_associations.py; makensis compiles the real macro expansions separately.
            // the icon it installs: a real .ico with every size Explorer asks for, small (PNG entries)
            let bytes = std::fs::read(dir.join("icons/filetypes").join(ico)).unwrap();
            assert_eq!(&bytes[..4], &[0, 0, 1, 0]);
            let n = u16::from_le_bytes([bytes[4], bytes[5]]) as usize;
            let mut sizes = vec![];
            for i in 0..n {
                let e = &bytes[6 + i * 16..22 + i * 16];
                let (len, off) = (u32::from_le_bytes(e[8..12].try_into().unwrap()) as usize, u32::from_le_bytes(e[12..16].try_into().unwrap()) as usize);
                let s = match e[0] { 0 => 256, w => w as u32 };
                assert_eq!(png_size(&bytes[off..off + len]), Some((s, s)), "{ico} entry {i}");
                sizes.push(s);
            }
            assert_eq!(sizes, vec![16, 24, 32, 48, 64, 128, 256], "{ico}");
            assert!(bytes.len() < 64 * 1024, "{ico}: {} bytes", bytes.len());
        }
        for m in [&post, &un] {
            assert!(m.contains("!insertmacro KILN_ASSOC_CHANGED"), "{m}");
        }
        assert!(body("KILN_ASSOC_CHANGED").contains("shell32::SHChangeNotify(i 0x08000000, i 0x1000"));
        assert!(!hooks.contains("UserChoice\""), "never the player's own choice");
        assert!(!hooks.lines().any(|l| l.contains("WriteReg") && l.contains("UserChoice")));
    }

    /// icon.ico, the Windows exe's and installer's icon: every size Windows asks for.
    #[test]
    fn the_windows_icon_has_every_size() {
        let ico = include_bytes!("../icons/icon.ico");
        assert_eq!(&ico[..4], &[0, 0, 1, 0]);
        let n = u16::from_le_bytes([ico[4], ico[5]]) as usize;
        let mut sizes: Vec<u32> = (0..n).map(|i| match ico[6 + i * 16] { 0 => 256, w => w as u32 }).collect();
        sizes.sort();
        assert_eq!(sizes, vec![16, 24, 32, 48, 64, 256]);
    }
}
