"""Which icon a file manager draws for .kiln and .kilnpack files: GTK 4's lookup (Nautilus) and Qt's (Dolphin).

Run with python -I launcher/src-tauri/linux/test_icon_lookup.py (TMPDIR picks the scratch folder). It lays out what
the deb installs (tauri.conf.json bundle.linux.deb.files: the XML and the hicolor icons in the system data folder) and
what the AppImage writes at its first start (the same files under $XDG_DATA_HOME, desktop.rs), compiles the MIME
database with update-mime-database, then asks a child process with a temporary home and the host's /usr/share for its
themes which file GTK 4 picks for each type's GIcon (g_content_type_get_icon, and its symbolic form) in Adwaita, and
which icon name Qt's MIME database gives and finds in Breeze. GTK tries every name of a GThemedIcon in one theme
before the next theme: a generic name Adwaita has (package-x-generic, application-x-generic) beats Kiln's hicolor
icon. Never the real home folder. Skipped without GTK 4's introspection, Adwaita or update-mime-database (the Qt
check: without PySide6 or Breeze).
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
CONFIG = json.loads((HERE.parent / "tauri.conf.json").read_text())
TYPES = {a["mimeType"]: a["ext"][0] for a in CONFIG["bundle"]["fileAssociations"]}
SIZES = (16, 32, 48, 64, 128, 256)

GTK_CHILD = r'''
import json, sys
import gi
gi.require_version("Gtk", "4.0")
from gi.repository import Gio, Gtk
theme = Gtk.IconTheme.new()  # its search path: $XDG_DATA_HOME/icons, ~/.icons, each $XDG_DATA_DIRS/icons
theme.set_theme_name(sys.argv[1])
out = []
for t in json.loads(sys.argv[2]):
    for symbolic in (False, True):
        icon = Gio.content_type_get_symbolic_icon(t) if symbolic else Gio.content_type_get_icon(t)
        for size in json.loads(sys.argv[3]):
            f = theme.lookup_by_gicon(icon, size, 1, Gtk.TextDirection.LTR, 0).get_file()
            out.append([t, symbolic, size, icon.get_names(), f.get_path() if f else None])
print(json.dumps(out))
'''

QT_CHILD = r'''
import json, os, sys
from PySide6.QtCore import QMimeDatabase
from PySide6.QtGui import QGuiApplication, QIcon
app = QGuiApplication([])
# the offscreen platform has no desktop theme: the search path a Unix desktop's theme gives (QGenericUnixTheme)
data = [os.environ["XDG_DATA_HOME"], *os.environ["XDG_DATA_DIRS"].split(":")]
QIcon.setThemeSearchPaths([os.path.expanduser("~/.icons"), *(d + "/icons" for d in data)])
QIcon.setThemeName(sys.argv[1])
db = QMimeDatabase()
out = []
for ext in json.loads(sys.argv[2]):
    m = db.mimeTypeForFile("x." + ext, QMimeDatabase.MatchMode.MatchExtension)
    out.append([ext, m.name(), m.iconName(), m.genericIconName(), QIcon.hasThemeIcon(m.iconName())])
print(json.dumps(out))
'''


def runs(*code):
    return subprocess.run([sys.executable, "-I", "-c", *code], capture_output=True).returncode == 0


HAVE_GTK = runs("import gi; gi.require_version('Gtk', '4.0'); from gi.repository import Gtk")
HAVE_QT = runs("import PySide6.QtGui")
MIME_TOOL = shutil.which("update-mime-database")


def lay_out(share):
    """The deb's /usr/share files (desktop.rs writes the same paths under $XDG_DATA_HOME) at `share`."""
    for dst, src in CONFIG["bundle"]["linux"]["deb"]["files"].items():
        if dst.startswith(("/usr/share/mime/", "/usr/share/icons/hicolor/")):
            to = share / dst.removeprefix("/usr/share/")
            to.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(HERE.parent / src, to)
    subprocess.run([MIME_TOOL, str(share / "mime")], check=True, capture_output=True,
                   env={"PATH": os.environ.get("PATH", "/usr/bin"), "XDG_DATA_HOME": str(share), "XDG_DATA_DIRS": "/usr/share"})


class Lookup(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="kiln-icon-lookup-"))
        self.home = self.root / "home"
        self.addCleanup(shutil.rmtree, self.root)

    def env(self, system):
        """A clean child environment: a temporary home, no display, the host's /usr/share after `system`."""
        data_dirs = f"{system}:/usr/share" if system else "/usr/share"
        return {"PATH": os.environ.get("PATH", "/usr/bin"), "HOME": str(self.home), "XDG_DATA_HOME": str(self.home / ".local/share"),
                "XDG_DATA_DIRS": data_dirs, "XDG_CONFIG_HOME": str(self.home / ".config"), "XDG_CACHE_HOME": str(self.home / ".cache"),
                "QT_QPA_PLATFORM": "offscreen"}

    def layouts(self):
        deb = self.root / "usr/share"
        lay_out(deb)
        yield "deb", self.env(deb)
        shutil.rmtree(self.root / "usr")
        lay_out(self.home / ".local/share")
        yield "AppImage", self.env(None)

    def child(self, code, env, *args):
        r = subprocess.run([sys.executable, "-I", "-c", code, *args], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        return json.loads(r.stdout)

    @unittest.skipUnless(HAVE_GTK and MIME_TOOL and Path("/usr/share/icons/Adwaita/index.theme").is_file(),
                         "needs GTK 4 introspection, update-mime-database and the Adwaita icon theme")
    def test_gtk4_draws_kilns_icon_in_adwaita(self):
        for layout, env in self.layouts():
            for t, symbolic, size, names, path in self.child(GTK_CHILD, env, "Adwaita", json.dumps(list(TYPES)), json.dumps(SIZES)):
                with self.subTest(layout=layout, type=t, symbolic=symbolic, size=size):
                    want = t.replace("/", "-")
                    self.assertIsNotNone(path, names)
                    self.assertTrue(Path(path).is_relative_to(self.root) and Path(path).stem == want, f"{names} -> {path}")

    @unittest.skipUnless(HAVE_QT and MIME_TOOL and Path("/usr/share/icons/breeze/index.theme").is_file(),
                         "needs PySide6, update-mime-database and the Breeze icon theme")
    def test_qt_finds_kilns_icon_name_in_breeze(self):
        # KDE (KFileItem, KIO::iconNameForUrl) draws the MIME type's own icon name when the theme chain has it and only
        # falls back to its generic name otherwise: Breeze inherits hicolor, where Kiln's icons are.
        for layout, env in self.layouts():
            for ext, mime, icon, generic, found in self.child(QT_CHILD, env, "breeze", json.dumps(list(TYPES.values()))):
                with self.subTest(layout=layout, ext=ext):
                    want = mime.replace("/", "-")
                    self.assertEqual((TYPES.get(mime), icon, found), (ext, want, True), generic)


if __name__ == "__main__":
    unittest.main()
