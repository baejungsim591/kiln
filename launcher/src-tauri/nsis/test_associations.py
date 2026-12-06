"""Registry-model regressions for the actual NSIS macros; never executes an .exe.

Run with python -I launcher/src-tauri/nsis/test_associations.py. The fallback is
Tauri's FileAssociation.nsh behavior, used until hooks override those macros.
This checks registry transitions, not Windows Explorer or NSIS runtime behavior.
"""
import json
from pathlib import Path
import re
import unittest

HERE = Path(__file__).resolve().parent
CONFIG = json.loads((HERE.parent / "tauri.conf.json").read_text())
FALLBACK = r'''
!macro APP_ASSOCIATE EXT FILECLASS DESCRIPTION ICON COMMANDTEXT COMMAND
ReadRegStr $R0 SHCTX "Software\Classes\.${EXT}" ""
WriteRegStr SHCTX "Software\Classes\.${EXT}" "${FILECLASS}_backup" "$R0"
WriteRegStr SHCTX "Software\Classes\.${EXT}" "" "${FILECLASS}"
WriteRegStr SHCTX "Software\Classes\${FILECLASS}" "" "${DESCRIPTION}"
WriteRegStr SHCTX "Software\Classes\${FILECLASS}\DefaultIcon" "" "${ICON}"
WriteRegStr SHCTX "Software\Classes\${FILECLASS}\shell\open\command" "" "${COMMAND}"
!macroend
!macro APP_UNASSOCIATE EXT FILECLASS
ReadRegStr $R0 SHCTX "Software\Classes\.${EXT}" "${FILECLASS}_backup"
WriteRegStr SHCTX "Software\Classes\.${EXT}" "" "$R0"
DeleteRegKey SHCTX "Software\Classes\${FILECLASS}"
!macroend
'''


def tokens(line):
    """NSIS strings: backslashes are literal; $\" escapes a quote."""
    return [t[1:-1].replace('$\\"', '"') if t.startswith(('"', '`')) else t
            for t in re.findall(r'"(?:\$\\"|[^"])*"|`[^`]*`|\S+', line)]


class Registry:
    def __init__(self):
        text = (HERE / "hooks.nsh").read_text()
        self.macros = {}
        for name, params, body in re.findall(r'^!macro (\S+)([^\n]*)\n(.*?)^!macroend', FALLBACK + text, re.M | re.S):
            self.macros[name] = (params.split(), body.splitlines())
        self.constants = dict(re.findall(r'^!define (\S+) "([^"\n]*)"', text, re.M))
        self.constants["MAINBINARYNAME"] = CONFIG["mainBinaryName"]
        self.constants["PRODUCTNAME"] = CONFIG["productName"]
        self.errors = False
        self.vars = {"$INSTDIR": r"C:\Users\Player\Kiln Launcher"}
        self.values = {}

    def key(self, path, name="", root="SHCTX"):
        return root, path.casefold(), name.casefold()

    def get(self, path, name="", root="SHCTX"):
        return self.values.get(self.key(path, name, root), "")

    def put(self, path, name, value, root="SHCTX"):
        self.values[self.key(path, name, root)] = value

    def run(self, macro, *args):
        params, lines = self.macros[macro]
        substitutions = self.constants | dict(zip(params, args))
        stack = []
        for raw in lines:
            raw = raw.strip()
            if not raw or raw.startswith(';'):
                continue
            raw = re.sub(r'\$\{([^}]+)\}', lambda m: substitutions.get(m[1], m[0]), raw)
            ts = tokens(raw)
            ts = [re.sub(r'\$(?:R[0-9]|INSTDIR)', lambda m: self.vars.get(m[0], ""), t) for t in ts]
            op, *a = ts
            if op == "${If}":
                parent = all(stack)
                if a == ["${Errors}"]:
                    stack.append(parent and self.errors)
                else:
                    assert a[1] in ("==", "!=")
                    equal = a[0].casefold() == a[2].casefold()
                    stack.append(parent and (equal if a[1] == "==" else not equal))
            elif op == "${EndIf}":
                stack.pop()
            elif op == "${Else}":
                stack[-1] = all(stack[:-1]) and not stack[-1]
            elif not all(stack):
                continue
            elif op == "ReadRegStr":
                # Read destination must not be expanded as a value.
                dest = tokens(raw)[1]
                self.vars[dest] = self.get(a[2], a[3], a[1])
                self.errors |= self.key(a[2], a[3], a[1]) not in self.values
            elif op == "StrCpy":
                self.vars[tokens(raw)[1]] = a[1]
            elif op == "ClearErrors":
                self.errors = False
            elif op == "!insertmacro":
                if a[0] != "KILN_ASSOC_CHANGED":
                    # Macro arguments expand before runtime registers, not after them.
                    self.run(a[0], *tokens(raw)[2:])
            elif op == "WriteRegStr":
                self.put(a[1], a[2], a[3], a[0])
            elif op == "DeleteRegValue":
                self.values.pop(self.key(a[1], a[2], a[0]), None)
            elif op == "DeleteRegKey":
                if a[0] == "/ifempty":
                    continue  # Empty keys contain no modeled values.
                root, path = a
                self.values = {k: v for k, v in self.values.items()
                               if not (k[0] == root and (k[1] == path.casefold() or k[1].startswith(path.casefold() + "\\")))}
            elif op in ("!insertmacro", "ClearErrors", "FileOpen", "IfErrors", "FileWrite", "FileClose", "SetOutPath", "File", "Delete", "RMDir"):
                continue  # File payload and notification compile checks are separate.
            else:
                raise AssertionError(f"unsupported instruction: {raw}")
        assert not stack

    def install(self, association):
        ext, name = association["ext"][0], association["name"]
        exe = self.vars["$INSTDIR"] + "\\" + CONFIG["mainBinaryName"] + ".exe"
        self.run("APP_ASSOCIATE", ext, name, association["description"], f'"{exe}",0', "Open with " + CONFIG["productName"], f'"{exe}" "%1"')
        self.run("NSIS_HOOK_POSTINSTALL")

    def uninstall(self, association):
        self.run("APP_UNASSOCIATE", association["ext"][0], association["name"])
        self.run("NSIS_HOOK_POSTUNINSTALL")


class Associations(unittest.TestCase):
    def test_update_is_idempotent_and_uninstall_leaves_no_self_backup(self):
        for a in CONFIG["bundle"]["fileAssociations"]:
            with self.subTest(a=a["ext"]):
                r = Registry()
                r.install(a)
                first = dict(r.values)
                r.install(a)
                self.assertEqual(r.values, first)
                r.uninstall(a)
                self.assertFalse(r.values, r.values)

    def test_existing_other_program_and_metadata_are_never_taken_over(self):
        for a in CONFIG["bundle"]["fileAssociations"]:
            with self.subTest(a=a["ext"]):
                r = Registry()
                ext = "Software\\Classes\\." + a["ext"][0]
                r.put(ext, "", "Other.Archive")
                r.put(ext, "Content Type", "application/other")
                r.put(ext + "\\OpenWithProgids", a["name"], "existing-value")
                before = dict(r.values)
                r.install(a)
                self.assertEqual(r.get(ext), "Other.Archive")
                self.assertEqual(r.get(ext, "Content Type"), "application/other")
                r.uninstall(a)
                self.assertEqual(r.values, before)

    def test_uninstall_preserves_a_new_default_and_repurposed_progid(self):
        for a in CONFIG["bundle"]["fileAssociations"]:
            with self.subTest(a=a["ext"]):
                r = Registry()
                r.install(a)
                ext = "Software\\Classes\\." + a["ext"][0]
                command = "Software\\Classes\\" + a["name"] + "\\shell\\open\\command"
                r.put(ext, "", "Other.NewChoice")
                r.put(command, "", '"C:\\Other\\app.exe" "%1"')
                r.uninstall(a)
                self.assertEqual(r.get(ext), "Other.NewChoice")
                self.assertEqual(r.get(command), '"C:\\Other\\app.exe" "%1"')

    def test_legacy_backups_survive_updates_but_self_references_do_not(self):
        for a in CONFIG["bundle"]["fileAssociations"]:
            for backup in ("Old.Archive", a["name"]):
                with self.subTest(a=a["ext"], backup=backup):
                    r = Registry()
                    ext = "Software\\Classes\\." + a["ext"][0]
                    r.put(ext, "", a["name"])
                    r.put(ext, a["name"] + "_backup", backup)
                    r.install(a)
                    r.install(a)
                    r.uninstall(a)
                    self.assertEqual(r.get(ext), "Old.Archive" if backup == "Old.Archive" else "")
                    self.assertEqual(r.get(ext, a["name"] + "_backup"), "")

    def test_foreign_progid_collision_is_left_alone(self):
        for a in CONFIG["bundle"]["fileAssociations"]:
            with self.subTest(a=a["ext"]):
                r = Registry()
                r.put("Software\\Classes\\" + a["name"] + "\\shell\\open\\command", "", "other.exe")
                before = dict(r.values)
                r.install(a)
                r.uninstall(a)
                self.assertEqual(r.values, before)

    def test_changed_metadata_and_custom_verbs_survive_uninstall(self):
        for a in CONFIG["bundle"]["fileAssociations"]:
            with self.subTest(a=a["ext"]):
                r = Registry()
                r.install(a)
                ext = "Software\\Classes\\." + a["ext"][0]
                custom = "Software\\Classes\\" + a["name"] + "\\shell\\edit\\command"
                r.put(ext, "Content Type", "application/player-customized")
                r.put(ext + "\\OpenWithProgids", a["name"], "player-customized")
                r.put(custom, "", "editor.exe")
                r.uninstall(a)
                self.assertEqual(r.get(ext, "Content Type"), "application/player-customized")
                self.assertEqual(r.get(ext + "\\OpenWithProgids", a["name"]), "player-customized")
                self.assertEqual(r.get(custom), "editor.exe")

    def test_default_icon_and_open_command_are_quoted_and_scoped(self):
        for a, icon in zip(CONFIG["bundle"]["fileAssociations"], ("kiln-mod.ico", "kiln-pack.ico")):
            r = Registry()
            r.install(a)
            base = "Software\\Classes\\" + a["name"]
            self.assertEqual(r.get(base + "\\DefaultIcon"), f'"{r.vars["$INSTDIR"]}\\filetypes\\{icon}",0')
            self.assertEqual(r.get(base + "\\shell\\open\\command"), f'"{r.vars["$INSTDIR"]}\\kiln-launcher.exe" "%1"')
            self.assertEqual(r.get(base), a["description"])
            self.assertTrue(all(key[0] == "SHCTX" for key in r.values))

    def test_user_choice_and_machine_scope_are_untouched(self):
        r = Registry()
        for a in CONFIG["bundle"]["fileAssociations"]:
            user_choice = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\." + a["ext"][0] + "\\UserChoice"
            r.put(user_choice, "ProgId", "Other.Explicit")
            r.put("Software\\Classes\\." + a["ext"][0], "", "System.Program", root="HKLM")
        before = dict(r.values)
        for a in CONFIG["bundle"]["fileAssociations"]:
            r.install(a)
            r.uninstall(a)
        self.assertEqual(r.values, before)


if __name__ == "__main__":
    unittest.main()
