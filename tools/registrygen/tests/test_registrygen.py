#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests of tools/registrygen/registrygen.py: schema checks, the ids lock, migrations, generated outputs.

    python3 -I tools/registrygen/tests/test_registrygen.py        (exit 0 = every test passed)
"""
import copy
import json
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))

import registrygen as rg  # noqa: E402
import declared_gen as dg  # noqa: E402

MINI = {
    "registrySchema": 1, "registry": "things", "typeName": "Thing", "version": "0.1.0",
    "stability": "experimental", "experimentalId": "KILNX031", "doc": "Test things.",
    "ids": {"game": "game:<stable name>", "mod": "<mod id>:<name>", "rule": "Lower-case debug names.", "names": "Made from the id."},
    "traits": {},
    "fields": {
        "size": {"type": "int", "min": 1, "max": 10, "applies": "worldLoad", "ops": "number", "doc": "Size."},
        "color": {"type": "enum", "values": ["red", "blue"], "applies": "now", "ops": "set"},
        "parts": {"type": "struct", "applies": "restart", "fields": {
            "a": {"type": "float", "min": 0, "max": 1, "ops": "number"}, "b": {"type": "bool", "ops": "set", "applies": "now"}}},
        "tags": {"type": "list", "of": {"type": "ref", "registry": "things"}, "maxItems": 3, "applies": "now", "ops": "list"},
        "rows": {"type": "list", "applies": "now", "ops": "list", "of": {"type": "struct", "typeName": "ThingRow", "fields": {
            "n": {"type": "int", "min": 0, "max": 9, "ops": "number"}, "inner": {"type": "struct", "fields": {"x": {"type": "float", "min": 0, "max": 1, "ops": "number"}}}}}},
        "fixed": {"type": "int", "min": 0, "max": 5, "readOnly": True, "applies": "restart"},
    },
    "entry": {"add": True, "remove": "hidden"},
    "raw": "allowed",
}


def migration(tree, frm, to, ids=None, fields=None, name="things"):
    mig = tree.root / "schema" / "registry" / "migrations"
    mig.mkdir(exist_ok=True)
    (mig / f"{name}-{frm}-{to}.json").write_text(json.dumps({"registry": name, "from": frm, "to": to, "ids": ids or {}, "fields": fields or {}}))


class Tree:
    """A made-up repository root with schema/registry/things.json."""

    def __init__(self, schema=None, lock=None):
        self.root = Path(tempfile.mkdtemp(prefix="registrygen-test-"))
        (self.root / "schema" / "registry").mkdir(parents=True)
        self.write(schema or MINI)
        if lock is not None:
            (self.root / "schema" / "registry" / "ids.lock.json").write_text(json.dumps(lock))

    def write(self, schema, name="things"):
        (self.root / "schema" / "registry" / f"{name}.json").write_text(json.dumps(schema))

    def lock(self):
        return json.loads((self.root / "schema" / "registry" / "ids.lock.json").read_text())

    def close(self):
        shutil.rmtree(self.root, ignore_errors=True)


class SchemaChecks(unittest.TestCase):
    def test_player_view_distances_are_generated_preset_fields(self):
        schemas = dg.load(REPO)
        doc = next(d for _, _, d in schemas if d["registry"] == "kiln:playerRules")
        fields = dg.leaf_rows(doc)
        lint = json.loads(dg.render_lint(schemas))["registries"]["kiln:playerRules"]["fields"]
        native = dg.render_native(schemas)
        for name in ("playerCompassDistance", "playerNameplateDistance", "playerNearDistance"):
            self.assertIn(name, fields)
            self.assertEqual(fields[name]["type"], "float")
            self.assertGreater(fields[name]["min"], 0)
            self.assertEqual(fields[name]["max"], 100000)
            self.assertEqual(fields[name]["joinedClient"], "now")
            self.assertEqual(fields[name], lint[name])
            self.assertIn('"' + name + '"', native)

    def errors_of(self, schema):
        t = Tree(schema)
        try:
            return rg.load(t.root).errors
        finally:
            t.close()

    def test_client_ownership_inherits_through_structs_and_lists(self):
        s = copy.deepcopy(MINI)
        s["side"] = "client"
        s["fields"] = {"settings": {"type": "struct", "applies": "restart", "joinedClient": "localOnly", "fields": {
            "scale": {"type": "float", "min": 0, "max": 1, "ops": "number"},
            "levels": {"type": "list", "ops": "list", "of": {"type": "struct", "fields": {
                "value": {"type": "int", "min": 0, "max": 9, "ops": "number"}}}},
            "shared": {"type": "int", "min": 0, "max": 9, "ops": "number", "side": "both", "joinedClient": "restart"}}}}
        t = Tree(s)
        try:
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            reg = model.registries["things"]
            rows = {r.path: r for r in reg.rows}
            for path in ("settings.scale", "settings.levels", "settings.levels[].value"):
                self.assertEqual((rows[path].spec["side"], rows[path].spec["joinedClient"], rows[path].applies),
                                 ("client", "localOnly", "restart"), path)
            self.assertEqual(rows["settings.shared"].spec["side"], "both")
            rg.update_lock(t.root)
            native = rg.render_native(model, t.lock())
            self.assertEqual(native.count('Side::Client, "localOnly"'), 3)
            cs = rg.render_cs_catalog(model, t.lock())
            self.assertEqual(cs.count('Side = "client"'), 3)
            self.assertEqual(cs.count('JoinedClient = "localOnly"'), 3)
            self.assertEqual(rg.CsWriter(model, t.lock(), reg).render().count('Side = "client"'), 3)
            doc = rg.render_doc(model, t.lock(), reg)
            self.assertEqual(doc.count("Read by game clients only."), 3)
            self.assertEqual(doc.count("| localOnly |"), 3)
        finally:
            t.close()

    def test_contradictory_ownership_is_refused(self):
        for side, joined in (("client", "restart"), ("client", "serverOnly"), ("server", "localOnly"),
                             ("both", "localOnly"), ("server", "now")):
            with self.subTest(side=side, joined=joined):
                s = copy.deepcopy(MINI)
                s["fields"]["size"].update(side=side, joinedClient=joined)
                errors = self.errors_of(s)
                self.assertTrue(any("things.size" in e and "side" in e and "joinedClient" in e for e in errors), errors)
        s = copy.deepcopy(MINI)
        s["side"] = "moon"
        self.assertTrue(any("side" in e for e in self.errors_of(s)))

    def test_ownership_changes_are_recorded_in_the_contract(self):
        t = Tree()
        try:
            rg.update_lock(t.root)
            s = copy.deepcopy(MINI)
            s["fields"]["size"].update(side="client", joinedClient="localOnly")
            t.write(s)
            model = rg.load(t.root)
            row = next(r for r in model.registries["things"].rows if r.path == "size")
            new = rg.contract(row)
            self.assertEqual((new.get("side"), new.get("joinedClient")), ("client", "localOnly"))
            additive, breaking = rg.contract_change(t.lock()["registries"]["things"]["fields"]["size"], new)
            self.assertEqual(additive, [])
            self.assertTrue(any("side" in e for e in breaking), breaking)
            self.assertTrue(any("joinedClient" in e for e in breaking), breaking)
            self.assertTrue(any("breaking change" in e for e in rg.lock_errors(model, t.lock())))
            # A client-available field with no ownership promise is not already personal.
            _, changed = rg.contract_change(dict(new, joinedClient="unknown"), new)
            self.assertTrue(any("joinedClient" in e for e in changed), changed)
            unknown = dict(new)
            unknown.pop("joinedClient")
            _, changed = rg.contract_change(unknown, new)
            self.assertTrue(any("joinedClient" in e for e in changed), changed)
            with self.assertRaises(rg.LockError):
                rg.update_lock(t.root)
        finally:
            t.close()

    def test_legacy_ownership_defaults_are_sparse_and_new_promises_are_locked(self):
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["joinedClient"] = "worldLoad"
        t = Tree(s)
        try:
            rg.update_lock(t.root)
            lock = t.lock()
            size = lock["registries"]["things"]["fields"]["size"]
            self.assertNotIn("side", size)
            self.assertEqual(size["joinedClient"], "worldLoad")
            size.pop("joinedClient")  # before this version, the lock did not record shared visibility
            (t.root / "schema/registry/ids.lock.json").write_text(json.dumps(lock))
            self.assertEqual(rg.lock_errors(rg.load(t.root), lock), [])
            rg.update_lock(t.root)
            self.assertEqual(t.lock(), lock)
            size["joinedClient"] = "worldLoad"
            (t.root / "schema/registry/ids.lock.json").write_text(json.dumps(lock))
            s["fields"]["size"]["joinedClient"] = "unknown"
            t.write(s)
            self.assertTrue(any("joinedClient" in e and "breaking change" in e for e in rg.lock_errors(rg.load(t.root), lock)))
        finally:
            t.close()

    def test_joined_client_marker_is_additive_and_generated(self):
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["joinedClient"] = "worldLoad"
        t = Tree(s)
        try:
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            rg.update_lock(t.root)
            doc = rg.render_doc(model, t.lock(), model.registries["things"])
            self.assertIn("Joined client", doc)
            self.assertIn("worldLoad", doc)
            cs = rg.render_cs_catalog(model, t.lock())
            self.assertIn('JoinedClient = "worldLoad"', cs)
        finally:
            t.close()

    # dev.32 displayname-reg (owner 11-29, DisplayName on every API type): every entry type gets DisplayName and
    # DisplayNameSource; a registry named by a rule says where its entries' names come from (ids.names), on its page and in the
    # property's XML doc; a registry of one entry is named after the registry
    def test_every_entry_has_a_display_name_and_says_where_it_comes_from(self):
        s = copy.deepcopy(MINI)
        s["ids"]["names"] = "The thing's catalog name."
        t = Tree(s)
        try:
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            rg.update_lock(t.root)
            reg = model.registries["things"]
            cs = rg.CsWriter(model, t.lock(), reg).render()
            self.assertIn("    public string DisplayName => RegistryDisplayNames.Of(Registry, Id).Name;", cs)
            self.assertIn("    public global::Kiln.DisplayNameSource DisplayNameSource => RegistryDisplayNames.Of(Registry, Id).Source;", cs)
            self.assertIn("(since 0.2.0-dev.32): the thing's catalog name.", cs)
            self.assertIn("- Names: `DisplayName` (never empty; [display names](../display-names.md)) is the thing's catalog name.",
                          rg.render_doc(model, t.lock(), reg))
            self.assertIn('IsSingleton(string registry) => registry is "";', rg.render_cs_catalog(model, t.lock()))
        finally:
            t.close()
        missing = copy.deepcopy(MINI)
        missing["ids"].pop("names", None)
        self.assertTrue(any("ids.names is missing" in e for e in self.errors_of(missing)))
        blank = copy.deepcopy(MINI)
        blank["ids"]["names"] = "  "
        self.assertTrue(any("ids.names is a text" in e for e in self.errors_of(blank)))

    def test_display_name_docs_do_not_predate_the_registry(self):
        # DisplayName arrived in dev.32, but a later registry's members cannot have existed before that registry.
        for introduced, expected in ((None, "0.2.0-dev.32"), ("0.2.0-dev.31", "0.2.0-dev.32"),
                                     ("0.2.0-dev.32.2", "0.2.0-dev.32.2"), ("0.2.0-dev.33", "0.2.0-dev.33")):
            with self.subTest(introduced=introduced):
                s = copy.deepcopy(MINI)
                if introduced:
                    s["doc"] += f" Since {introduced}."
                t = Tree(s)
                try:
                    rg.update_lock(t.root)
                    model = rg.load(t.root)
                    cs = rg.CsWriter(model, t.lock(), model.registries["things"]).render()
                    self.assertIn(f"never null or empty (since {expected}):", cs)
                    self.assertIn(f'Where <see cref="DisplayName"/> comes from. Since {expected}.</summary>', cs)
                finally:
                    t.close()

    def test_a_registry_of_one_entry_is_named_after_the_registry(self):
        s = copy.deepcopy(MINI)
        s["ids"] = {"game": "game:things", "mod": "(none: one entry)", "rule": "One entry, game:things."}
        t = Tree(s)
        try:
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            rg.update_lock(t.root)
            reg = model.registries["things"]
            self.assertIn("    public string DisplayName => RegistryDisplayNames.Singleton(Registry).Name;", rg.CsWriter(model, t.lock(), reg).render())
            self.assertIn('IsSingleton(string registry) => registry is "things";', rg.render_cs_catalog(model, t.lock()))
            self.assertIn('the registry\'s name as words ("Things")', rg.render_doc(model, t.lock(), reg))
        finally:
            t.close()

    def test_invalid_joined_client_marker_is_refused(self):
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["joinedClient"] = "laterMaybe"
        self.assertTrue(any("joinedClient" in e for e in self.errors_of(s)))

    # owner 2026-11-26 ("make it a registry"): a schema may declare how many edits of it one call takes; registrygen carries
    # it into the native descriptor, RegistrySchema.EditsPerCall and the page; without it, 4096
    def test_edits_per_call_is_declared_per_registry_and_generated(self):
        for value in (16384, 4096):
            s = copy.deepcopy(MINI)
            s["editsPerCall"] = value
            t = Tree(s)
            try:
                model = rg.load(t.root)
                self.assertEqual(model.errors, [])
                rg.update_lock(t.root)
                lock = t.lock()
                self.assertIn(f", {value}u, ", rg.render_native(model, lock))
                self.assertIn(f'["things"] = {value},', rg.render_cs_catalog(model, lock))
                self.assertIn(f"Edits per call: {value:,}.", rg.render_doc(model, lock, model.registries["things"]))
            finally:
                t.close()
        t = Tree(MINI)
        try:
            model = rg.load(t.root)
            rg.update_lock(t.root)
            self.assertIn(", 4096u, ", rg.render_native(model, t.lock()))
            self.assertIn('["things"] = 4096,', rg.render_cs_catalog(model, t.lock()))
            self.assertIn("Edits per call: 4,096. ", rg.render_doc(model, t.lock(), model.registries["things"]))
        finally:
            t.close()
        for bad in (0, 4095, 16385, 5000.5, "8192", True):
            s = copy.deepcopy(MINI)
            s["editsPerCall"] = bad
            self.assertTrue(any("editsPerCall" in e for e in self.errors_of(s)), bad)

    # dev.32 R3c: a registry that takes no entry add or remove says why (entry.addDoc / removeDoc): the native descriptor carries
    # both into the refusal, the page shows them; Kiln words only, as every doc
    def test_entry_reasons_are_generated_for_a_registry_without_entry_operations(self):
        s = copy.deepcopy(MINI)
        s["entry"] = {"add": False, "addDoc": "Things are the game's own.", "remove": False, "removeDoc": "A saved world needs every thing."}
        t = Tree(s)
        try:
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            rg.update_lock(t.root)
            native = rg.render_native(model, t.lock())
            self.assertIn('"Things are the game\'s own.", "A saved world needs every thing."}', native)
            doc = rg.render_doc(model, t.lock(), model.registries["things"])
            self.assertIn("): no. Things are the game's own.", doc)
            self.assertIn("- Remove: no. A saved world needs every thing.", doc)
        finally:
            t.close()
        t = Tree(MINI)
        try:
            model = rg.load(t.root)
            rg.update_lock(t.root)
            self.assertIn(', 4096u, "", ""},', rg.render_native(model, t.lock()))
        finally:
            t.close()
        bad = copy.deepcopy(MINI)
        bad["entry"]["addDoc"] = "The keen::Thing resource."
        self.assertTrue(any("entry.addDoc" in e for e in self.errors_of(bad)))
        wrong = copy.deepcopy(MINI)
        wrong["entry"]["addDoc"] = 3
        self.assertTrue(any("addDoc" in e for e in self.errors_of(wrong)))

    def test_mini_is_valid(self):
        self.assertEqual(self.errors_of(MINI), [])

    def test_leaf_without_applies_is_refused(self):
        s = copy.deepcopy(MINI)
        del s["fields"]["size"]["applies"]
        errs = self.errors_of(s)
        self.assertTrue(any("things.size" in e and "applies" in e for e in errs), errs)

    def test_struct_leaf_inherits_applies(self):
        m = rg.load(Tree(MINI).root)
        by = {f.path: f for f in m.registries["things"].leaves}
        self.assertEqual(by["parts.a"].applies, "restart")
        self.assertEqual(by["parts.b"].applies, "now")
        self.assertEqual(by["rows[].inner.x"].applies, "now")

    def test_ops_must_fit_the_type(self):
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["ops"] = "list"
        self.assertTrue(any("things.size" in e and "ops" in e for e in self.errors_of(s)))
        s = copy.deepcopy(MINI)
        s["fields"]["color"]["ops"] = "number"
        self.assertTrue(any("things.color" in e for e in self.errors_of(s)))

    def test_read_only_takes_no_ops(self):
        s = copy.deepcopy(MINI)
        s["fields"]["fixed"]["ops"] = "number"
        self.assertTrue(any("things.fixed" in e and "read-only" in e for e in self.errors_of(s)))

    def test_ref_to_an_unknown_registry(self):
        s = copy.deepcopy(MINI)
        s["fields"]["tags"]["of"]["registry"] = "nowhere"
        self.assertTrue(any("nowhere" in e for e in self.errors_of(s)))

    def test_kiln_names_only(self):
        s = copy.deepcopy(MINI)
        s["fields"]["Size"] = s["fields"].pop("size")
        self.assertTrue(any("Size" in e for e in self.errors_of(s)))
        s = copy.deepcopy(MINI)
        s["fields"]["color"]["values"] = ["Red", "blue"]
        self.assertTrue(any("Red" in e for e in self.errors_of(s)))
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["doc"] = "maxStackSize at +0x14"
        self.assertTrue(any("offset" in e for e in self.errors_of(s)))

    def test_every_number_has_a_range(self):
        for path in (("size",), ("parts", "fields", "a"), ("rows", "of", "fields", "n")):
            s = copy.deepcopy(MINI)
            node = s["fields"]
            for p in path[:-1]:
                node = node[p]
            del node[path[-1]]["max"]
            errs = self.errors_of(s)
            self.assertTrue(any("min and max" in e for e in errs), (path, errs))
        s = copy.deepcopy(MINI)
        s["fields"]["tags"] = {"type": "list", "of": {"type": "int", "min": 0}, "applies": "now", "ops": "list"}
        self.assertTrue(any("things.tags[]" in e and "min and max" in e for e in self.errors_of(s)))

    def test_ids_are_lower_case(self):
        s = copy.deepcopy(MINI)
        s["ids"]["game"] = "Game:<stable name>"
        self.assertTrue(any("ids.game" in e and "lower case" in e for e in self.errors_of(s)))

    def test_min_above_max(self):
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["min"] = 20
        self.assertTrue(any("things.size" in e and "min" in e for e in self.errors_of(s)))

    def test_experimental_needs_its_id(self):
        s = copy.deepcopy(MINI)
        del s["experimentalId"]
        self.assertTrue(any("experimentalId" in e for e in self.errors_of(s)))

    def test_list_of_lists_is_refused(self):
        s = copy.deepcopy(MINI)
        s["fields"]["deep"] = {"type": "list", "applies": "now", "ops": "list", "of": {"type": "list", "of": {"type": "int", "min": 0, "max": 1}}}
        self.assertTrue(any("things.deep" in e for e in self.errors_of(s)))

    def test_optional_refs(self):
        s = copy.deepcopy(MINI)
        s["fields"]["other"] = {"type": "ref", "registry": "things", "optional": True, "applies": "now", "ops": "set"}
        self.assertEqual(self.errors_of(s), [])
        s["fields"]["size"]["optional"] = True
        self.assertTrue(any("things.size" in e and "optional" in e for e in self.errors_of(s)))

    def test_fixed_length_lists(self):
        s = copy.deepcopy(MINI)
        s["fields"]["three"] = {"type": "list", "of": {"type": "int", "min": 0, "max": 9}, "fixedLength": 3, "applies": "restart", "ops": "indexed"}
        self.assertEqual(self.errors_of(s), [])
        s["fields"]["three"]["ops"] = "list"
        self.assertTrue(any("things.three" in e and "indexed" in e for e in self.errors_of(s)))
        s["fields"]["three"] = {"type": "list", "of": {"type": "int", "min": 0, "max": 9}, "lengthField": "size", "lengthOffset": 1, "applies": "restart", "ops": "indexed"}
        self.assertTrue(any("things.three" in e and "read-only" in e for e in self.errors_of(s)))   # size is writable
        s["fields"]["three"]["lengthField"] = "fixed"
        self.assertEqual(self.errors_of(s), [])
        s["fields"]["three"]["lengthField"] = "nowhere"
        self.assertTrue(any("nowhere" in e for e in self.errors_of(s)))
        s["fields"]["tags"]["ops"] = "indexed"
        self.assertTrue(any("things.tags" in e for e in self.errors_of(s)))   # indexed needs a fixed length

    def test_duplicate_type_names(self):
        s = copy.deepcopy(MINI)
        s["fields"]["parts"]["typeName"] = "ThingRow"
        self.assertTrue(any("ThingRow" in e and "twice" in e for e in self.errors_of(s)))
        s = copy.deepcopy(MINI)
        s["fields"]["parts"]["typeName"] = "RegistryId"
        self.assertTrue(any("RegistryId" in e for e in self.errors_of(s)))

    def test_a_generated_type_never_takes_a_kiln_type_name(self):
        """dev.32 review-beta1: Kiln.Registry's generated CreatureKind and ArsenalAttack had the names of Kiln.Creatures'
        shipped types, so `CreatureKind` in a registry mod with both usings did not compile (CS0104)."""
        t = Tree(copy.deepcopy(MINI))
        try:
            api = t.root / "managed" / "services" / "Kiln.Other"
            api.mkdir(parents=True)
            (api / "PublicAPI.Shipped.txt").write_text("#nullable enable\nKiln.ThingRow\nKiln.Other.ThingParts.get -> int\n")
            (api / "PublicAPI.Unshipped.txt").write_text("[KILNX031]Kiln.ThingColor\n")
            errs = rg.load(t.root).errors
            self.assertTrue(any("ThingRow" in e and "Kiln.ThingRow (Kiln.Other)" in e and "CS0104" in e for e in errs), errs)
            self.assertTrue(any("ThingColor" in e and "Kiln.ThingColor" in e for e in errs), errs)
            self.assertFalse(any("ThingParts" in e and "CS0104" in e for e in errs), errs)   # a member line, not a type
            own = t.root / "managed" / "services" / "Kiln.Registry"
            own.mkdir(parents=True)
            (own / "PublicAPI.Unshipped.txt").write_text("Kiln.ThingEntry\n")   # Kiln.Registry's own record is not Kiln's
            self.assertFalse(any("ThingEntry" in e and "CS0104" in e for e in rg.load(t.root).errors))
        finally:
            shutil.rmtree(t.root, ignore_errors=True)

    def test_one_enum_serves_several_registries(self):
        """dev.32 api-shape: one name for one set of values. A second registry's field names the first's enum (typeName) with
        the same values, or the same plus the one C# reads as null (nullValue): the enum is declared once, in the first
        registry's file, and the nullValue field is its nullable. Other values under the name are a second type: refused."""
        s = copy.deepcopy(MINI)
        s["fields"]["color"]["typeName"] = "Hue"
        o = copy.deepcopy(MINI)
        o["registry"], o["typeName"] = "others", "Other"
        o["fields"] = {"tint": {"type": "enum", "values": ["none", "red", "blue"], "nullValue": "none", "typeName": "Hue",
                                "applies": "now", "ops": "set"}}
        t = Tree(s)
        try:
            rg.update_lock(t.root)        # things first in the lock: its file declares the enum
            t.write(o, "others")
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            rg.update_lock(t.root)
            out = rg.render(model, rg.read_lock(t.root))
            things, others = out["managed/services/Kiln.Registry/Generated/Things.gen.cs"], out["managed/services/Kiln.Registry/Generated/Others.gen.cs"]
            self.assertIn("public enum Hue", things)
            self.assertNotIn("public enum Hue", others)
            self.assertIn("/// <summary>The values of things.color and others.tint.</summary>", things)
            self.assertIn('    internal static readonly string[] All = { "red", "blue" };', things)
            self.assertIn('public Hue? Tint { get => RegistryCells.OptionalEnum(_c, OtherFields.Tint, _i, HueNames.All, "none") is int k ? (Hue)k : null; '
                          'set => RegistryCells.SetOptionalEnum(_c, OtherFields.Tint, _i, HueNames.All, "none", (int?)value); }', others)
            # the lock keeps the field's contract (its values, none included): nullValue is C#'s only
            self.assertEqual(t.lock()["registries"]["others"]["fields"]["tint"]["values"], ["none", "red", "blue"])
            o["fields"]["tint"]["values"] = ["none", "red", "green"]
            t.write(o, "others")
            self.assertTrue(any("Hue" in e and "twice" in e for e in rg.load(t.root).errors))
            o["fields"]["tint"]["nullValue"] = "grey"
            t.write(o, "others")
            self.assertTrue(any("nullValue" in e for e in rg.load(t.root).errors))
        finally:
            t.close()

    def test_cs_name_names_the_property_only(self):
        """review of api-shape (owner 11-27): a field's C# property may have another name than the field (csName, C# only: the
        data's name, the lock and the field catalog keep the field's), so a property that shipped with another type keeps its
        name beside the new one (loot.fixedRarity is ItemLootEntry.Rarity; dev.31's FixedRarity stays, hand-written). It is a C#
        name, of a leaf, and names no other property of the same type."""
        s = copy.deepcopy(MINI)
        s["fields"]["color"]["csName"] = "Hue"
        s["fields"]["rows"]["of"]["fields"]["n"]["csName"] = "Number"
        t = Tree(s)
        try:
            rg.update_lock(t.root)
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            cs = rg.render(model, rg.read_lock(t.root))["managed/services/Kiln.Registry/Generated/Things.gen.cs"]
            self.assertIn('    [RegistryField("things.color", RegistryApplies.Now)]\n    public ThingColor Hue { get => ', cs)
            self.assertIn('    [RegistryField("things.rows[].n", RegistryApplies.Now)]\n    public int Number { get => ', cs)
            self.assertNotIn(" Color { get", cs)
            self.assertIn("internal const int Color = ", cs)  # the field's id keeps the field's name
            self.assertIn("color", t.lock()["registries"]["things"]["fields"])
            self.assertNotIn("csName", json.dumps(t.lock()))
        finally:
            t.close()
        for spec, why in ((dict(s["fields"]["color"], csName="hue"), "csName"), ):
            bad = copy.deepcopy(MINI)
            bad["fields"]["color"] = spec
            self.assertTrue(any(why in e for e in self.errors_of(bad)), why)
        clash = copy.deepcopy(MINI)
        clash["fields"]["color"]["csName"] = "Size"     # the property of "size"
        self.assertTrue(any("csName" in e and "Size" in e for e in self.errors_of(clash)))
        group = copy.deepcopy(MINI)
        group["fields"]["parts"]["csName"] = "Pieces"   # a struct's type and property follow its name
        self.assertTrue(any("csName" in e for e in self.errors_of(group)))

    def test_game_member_names_are_refused(self):
        t = Tree(MINI)
        try:
            (t.root / "regmap" / "common").mkdir(parents=True)
            (t.root / "regmap" / "common" / "things.json").write_text(json.dumps({"regmap": 1, "registry": "things",
                "entries": {"kind": "resource", "resourceType": "keen::ThingInfo"}, "rows": {"size": {"paths": ["maxStackSize"]}}}))
            for where in ("doc", "rule", "trait", "removeDoc"):
                s = copy.deepcopy(MINI)
                text = "uses maxStackSize"
                if where == "doc":
                    s["fields"]["size"]["doc"] = text
                elif where == "rule":
                    s["ids"]["rule"] = text
                elif where == "trait":
                    s["traits"] = {"big": text}
                else:
                    s["entry"]["removeDoc"] = text
                t.write(s)
                errs = rg.load(t.root).errors
                self.assertTrue(any("maxStackSize" in e for e in errs), (where, errs))
            s = copy.deepcopy(MINI)
            s["ids"]["rule"] = "named after keen::ThingInfo"
            t.write(s)
            self.assertTrue(any("ThingInfo" in e for e in rg.load(t.root).errors))
        finally:
            t.close()

    def test_flattened_paths(self):
        m = rg.load(Tree(MINI).root)
        paths = [f.path for f in m.registries["things"].rows]
        self.assertEqual(paths, ["size", "color", "parts.a", "parts.b", "tags", "rows", "rows[].n", "rows[].inner.x", "fixed"])


class Lock(unittest.TestCase):
    def setUp(self):
        self.t = Tree()

    def tearDown(self):
        self.t.close()

    def test_unlocked_names_fail_the_check(self):
        m = rg.load(self.t.root)
        errs = rg.lock_errors(m, rg.read_lock(self.t.root))
        self.assertTrue(any("things.size" in e and "ids.lock.json" in e for e in errs), errs)

    def test_lock_assigns_ids_in_order(self):
        rg.update_lock(self.t.root)
        lock = self.t.lock()
        reg = lock["registries"]["things"]
        self.assertEqual(reg["id"], 1)
        self.assertEqual(reg["fields"]["size"]["id"], 1)
        self.assertEqual(reg["fields"]["fixed"]["id"], 9)
        self.assertEqual(reg["fields"]["size"]["since"], "0.1.0")
        self.assertEqual(rg.lock_errors(rg.load(self.t.root), rg.read_lock(self.t.root)), [])

    def test_lock_is_stable(self):
        rg.update_lock(self.t.root)
        first = self.t.lock()
        rg.update_lock(self.t.root)
        self.assertEqual(first, self.t.lock())

    def errs(self):
        return rg.lock_errors(rg.load(self.t.root), rg.read_lock(self.t.root))

    def test_removed_field_needs_retire(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        del s["fields"]["color"]
        s["version"] = "0.2.0"
        self.t.write(s)
        migration(self.t, "0.1.0", "0.2.0")
        self.assertTrue(any("things.color" in e and "retire" in e for e in self.errs()), self.errs())
        rg.retire(self.t.root, "things.color", "0.2.0")
        rg.update_lock(self.t.root)
        self.assertEqual(self.errs(), [])
        self.assertEqual(self.t.lock()["registries"]["things"]["retired"]["color"]["retiredIn"], "0.2.0")

    def test_retire_needs_a_breaking_step(self):
        rg.update_lock(self.t.root)
        with self.assertRaises(rg.LockError) as e:
            rg.retire(self.t.root, "things.color", "0.1.1")   # in 0.x the minor acts as the major
        self.assertIn("0.2.0", str(e.exception))
        with self.assertRaises(rg.LockError):
            rg.retire(self.t.root, "things.color", "0.1.0")

    def test_retired_name_is_never_reused(self):
        rg.update_lock(self.t.root)
        rg.retire(self.t.root, "things.color", "0.2.0")
        s = copy.deepcopy(MINI)
        s["version"] = "0.2.0"
        self.t.write(s)
        migration(self.t, "0.1.0", "0.2.0")
        self.assertTrue(any("things.color" in e and "retired" in e for e in self.errs()), self.errs())  # color is back
        with self.assertRaises(rg.LockError):
            rg.update_lock(self.t.root)

    def test_new_ids_never_reuse_retired_ones(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        del s["fields"]["fixed"]
        s["fields"]["weight"] = {"type": "int", "min": 0, "max": 9, "applies": "now", "ops": "number"}
        s["version"] = "0.2.0"
        self.t.write(s)
        migration(self.t, "0.1.0", "0.2.0")
        rg.retire(self.t.root, "things.fixed", "0.2.0")
        rg.update_lock(self.t.root)
        reg = self.t.lock()["registries"]["things"]
        self.assertEqual(reg["retired"]["fixed"]["id"], 9)
        self.assertEqual(reg["fields"]["weight"]["id"], 10)
        self.assertEqual(reg["fields"]["weight"]["since"], "0.2.0")

    def test_breaking_step_needs_a_migration(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        s["version"] = "0.2.0"
        s["fields"]["size"]["max"] = 5          # narrower: breaking
        self.t.write(s)
        self.assertTrue(any("migrations/things-0.1.0-0.2.0.json" in e for e in self.errs()), self.errs())
        with self.assertRaises(rg.LockError) as e:
            rg.update_lock(self.t.root)          # the reviewer's case: lock may not raise the version without it
        self.assertIn("migrations/things-0.1.0-0.2.0.json", str(e.exception))
        migration(self.t, "0.1.0", "0.2.0")
        rg.update_lock(self.t.root)
        self.assertEqual(self.errs(), [])
        lock = self.t.lock()["registries"]["things"]
        self.assertEqual([h["version"] for h in lock["history"]], ["0.1.0", "0.2.0"])
        self.assertEqual(lock["fields"]["size"]["max"], 5)
        # the migration file removed afterwards: --check finds the step without it
        (self.t.root / "schema" / "registry" / "migrations" / "things-0.1.0-0.2.0.json").unlink()
        self.assertTrue(any("migrations/things-0.1.0-0.2.0.json" in e for e in self.errs()), self.errs())

    def test_stable_major(self):
        s = copy.deepcopy(MINI)
        s["version"] = "1.0.0"
        self.t.write(s)
        rg.update_lock(self.t.root)
        s["version"] = "1.1.0"
        s["fields"]["size"]["min"] = 2            # narrower within 1.x
        self.t.write(s)
        self.assertTrue(any("things.size" in e and "2.0.0" in e for e in self.errs()), self.errs())
        s["version"] = "2.0.0"
        self.t.write(s)
        self.assertTrue(any("migrations/things-1.0.0-2.0.0.json" in e for e in self.errs()))
        migration(self.t, "1.0.0", "2.0.0")
        rg.update_lock(self.t.root)
        self.assertEqual(self.errs(), [])

    def test_migration_shape(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        s["version"] = "0.2.0"
        self.t.write(s)
        migration(self.t, "0.1.0", "0.2.0", fields={"size": "nowhere"})
        self.assertTrue(any("nowhere" in e for e in self.errs()), self.errs())
        migration(self.t, "0.1.0", "0.2.0", ids={"game:a": "Game:B"})
        self.assertTrue(any("Game:B" in e for e in self.errs()), self.errs())
        (self.t.root / "schema" / "registry" / "migrations" / "things-0.1.0-0.2.0.json").write_text(json.dumps({"ids": []}))
        self.assertTrue(any("things-0.1.0-0.2.0.json" in e for e in self.errs()), self.errs())

    def test_additive_changes_within_a_minor(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        s["version"] = "0.1.1"
        s["fields"]["size"]["max"] = 20                     # wider
        s["fields"]["color"]["values"] = ["red", "blue", "green"]   # appended
        s["fields"]["size"]["applies"] = "now"              # earlier
        s["fields"]["weight"] = {"type": "int", "min": 0, "max": 9, "applies": "now", "ops": "number"}  # new
        self.t.write(s)
        rg.update_lock(self.t.root)
        self.assertEqual(self.errs(), [])
        f = self.t.lock()["registries"]["things"]["fields"]
        self.assertEqual(f["size"]["max"], 20)
        self.assertEqual(f["color"]["values"], ["red", "blue", "green"])

    def test_breaking_changes_within_a_minor(self):
        cases = {
            "narrower": lambda s: s["fields"]["size"].__setitem__("max", 5),
            "reordered": lambda s: s["fields"]["color"].__setitem__("values", ["blue", "red"]),
            "value gone": lambda s: s["fields"]["color"].__setitem__("values", ["red"]),
            "kind": lambda s: s["fields"]["size"].__setitem__("type", "float"),
            "ops": lambda s: s["fields"]["size"].__setitem__("ops", "set"),
            "later": lambda s: s["fields"]["color"].__setitem__("applies", "restart"),
            "read-only": lambda s: s["fields"]["parts"]["fields"]["a"].__setitem__("readOnly", True) or s["fields"]["parts"]["fields"]["a"].pop("ops"),
        }
        for name, change in cases.items():
            t = Tree()
            try:
                rg.update_lock(t.root)
                s = copy.deepcopy(MINI)
                s["version"] = "0.1.1"
                change(s)
                t.write(s)
                errs = rg.lock_errors(rg.load(t.root), rg.read_lock(t.root))
                self.assertTrue(any("0.2.0" in e for e in errs), (name, errs))
                with self.assertRaises(rg.LockError, msg=name):
                    rg.update_lock(t.root)
            finally:
                t.close()

    def test_a_change_needs_a_version_bump(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["max"] = 20
        self.t.write(s)
        self.assertTrue(any("things.size" in e and "version" in e for e in self.errs()), self.errs())

    def test_lock_records_each_fields_contract(self):
        rg.update_lock(self.t.root)
        f = self.t.lock()["registries"]["things"]["fields"]
        self.assertEqual(f["size"], {"id": 1, "since": "0.1.0", "kind": "int", "applies": "worldLoad", "ops": "number", "readOnly": False, "min": 1, "max": 10})
        self.assertEqual(f["color"]["values"], ["red", "blue"])
        self.assertEqual(f["tags"]["element"], "ref")

    def test_version_may_not_go_down(self):
        rg.update_lock(self.t.root)
        s = copy.deepcopy(MINI)
        s["version"] = "0.0.9"
        self.t.write(s)
        self.assertTrue(any("0.0.9" in e for e in self.errs()), self.errs())


class Outputs(unittest.TestCase):
    def setUp(self):
        self.t = Tree()
        rg.update_lock(self.t.root)
        self.out = rg.render(rg.load(self.t.root), rg.read_lock(self.t.root))

    def tearDown(self):
        self.t.close()

    def test_every_output_named(self):
        self.assertEqual(sorted(self.out), sorted([
            "native/services/content/registry/schema.g.h",
            "managed/services/Kiln.Registry/Generated/Things.gen.cs",
            "managed/services/Kiln.Registry/Generated/RegistrySchema.gen.cs",
            "schema/registry-section.schema.json",
            "docs/kiln/modding/registries/things.md",
            "managed/Kiln.Analyzers/src/Kiln.Analyzers/RegistryHints.g.cs",
        ]))

    def test_deterministic(self):
        again = rg.render(rg.load(self.t.root), rg.read_lock(self.t.root))
        self.assertEqual(self.out, again)

    def test_native_ids_follow_the_lock(self):
        h = self.out["native/services/content/registry/schema.g.h"]
        self.assertIn("things_size = 0x00010001u", h)
        self.assertIn("things_fixed = 0x00010009u", h)
        self.assertIn('"rows[].inner.x"', h)
        self.assertIn("Applies::WorldLoad", h)

    def test_csharp_carries_applies_on_every_leaf(self):
        cs = self.out["managed/services/Kiln.Registry/Generated/Things.gen.cs"]
        for path, applies in [("size", "WorldLoad"), ("color", "Now"), ("parts.a", "Restart"), ("parts.b", "Now"),
                              ("tags", "Now"), ("rows", "Now"), ("rows[].n", "Now"), ("rows[].inner.x", "Now"), ("fixed", "Restart")]:
            self.assertEqual(cs.count(f'[RegistryField("things.{path}", RegistryApplies.{applies})]'), 1, path)
        self.assertIn('CodeAnalysis.Experimental("KILNX031"', cs)
        self.assertIn("public sealed partial class ThingEntry", cs)
        self.assertIn("public sealed partial class ThingRow", cs)
        self.assertIn("public int Fixed => ", cs)  # read-only: no setter
        self.assertIn("public RegistryValueList<RegistryId> Tags =>", cs)
        self.assertIn("public RegistryEntryList<ThingRow> Rows =>", cs)

    def test_section_schema_names_the_fields(self):
        s = json.loads(self.out["schema/registry-section.schema.json"])
        things = s["$defs"]["things"]
        self.assertEqual(sorted(things["$defs"]["field"]["enum"]), sorted(["size", "color", "parts.a", "parts.b", "tags", "rows", "rows[].n", "rows[].inner.x"]))

    def test_docs_show_applies(self):
        md = self.out["docs/kiln/modding/registries/things.md"]
        self.assertIn("| `size` | int 1..10 | worldLoad |", md)
        self.assertIn("Do not edit", md)
        self.assertIn("are reserved", md)
        self.assertIn("\x60game\x60 and \x60kiln\x60", md)

    def test_value_lists_set_by_index_and_element_identities_are_given(self):
        """dev.32 api-shape: a list of plain values sets an element by index (a data pack's tags[0]); a read-only leaf of a
        list's elements (its identity) has a setter, for an element the callback appends (the stage refuses it on others)."""
        s = copy.deepcopy(MINI)
        s["fields"]["rows"]["of"]["fields"]["key"] = {"type": "ref", "registry": "things", "readOnly": True}
        t = Tree(s)
        try:
            rg.update_lock(t.root)
            cs = rg.render(rg.load(t.root), rg.read_lock(t.root))["managed/services/Kiln.Registry/Generated/Things.gen.cs"]
            self.assertIn("public RegistryValueList<RegistryId> Tags => new(_c, ThingFields.Tags, static (c, i) => RegistryCells.Id(c, ThingFields.Tags, i), "
                          "static (c, i, v) => RegistryCells.Set(c, ThingFields.Tags, i, v));", cs)
            self.assertIn("public RegistryId Key { get => RegistryCells.Id(_c, ThingFields.RowsKey, _i); set => RegistryCells.Set(_c, ThingFields.RowsKey, _i, value); }", cs)
            self.assertIn("public int Fixed => ", cs)  # a read-only field of the entry itself: no setter
        finally:
            t.close()

    def test_section_select_takes_both_forms(self):
        """ir.cpp selector_of reads "select" as a plain string or as {"id": ...} (the IR's schema and the samples use both):
        the section's schema takes what the parser takes, so lint never refuses a working data pack's selector."""
        s = json.loads(self.out["schema/registry-section.schema.json"])
        forms = s["$defs"]["select"]["anyOf"]
        self.assertIn({"type": "string", "minLength": 1}, forms)
        obj = next(f for f in forms if f.get("type") == "object")
        self.assertEqual(obj["required"], ["id"])
        self.assertEqual(sorted(obj["properties"]), ["has", "hasNot", "id", "where"])

    def test_section_checks_list_elements(self):
        """A list field's list ops name its elements by its own schema (ir.cpp struct_of): an element's struct as a nested
        object, as the C# types and the docs show it, or by the older dotted leaves; a name the element lacks is refused."""
        s = json.loads(self.out["schema/registry-section.schema.json"])
        things = s["$defs"]["things"]["$defs"]
        checks = {c["if"]["properties"]["field"]["const"]: c["then"]["properties"]["list"]["$ref"] for c in things["edit"]["allOf"]}
        self.assertEqual(checks, {"tags": "#/$defs/things/$defs/list.tags", "rows": "#/$defs/things/$defs/list.rows"})
        ops = next(f for f in things["list.rows"]["anyOf"] if f.get("type") == "object")["properties"]
        el = ops["append"]["items"]
        self.assertFalse(el["additionalProperties"])
        self.assertEqual(sorted(el["properties"]), ["inner", "inner.x", "n"])
        self.assertEqual(el["properties"]["inner"], {"type": "object", "additionalProperties": False,
                                                    "properties": {"x": {"type": "number", "minimum": 0, "maximum": 1}}})
        self.assertEqual(el["properties"]["n"], {"type": "number", "minimum": 0, "maximum": 9})
        self.assertEqual(ops["remove"]["items"], el)
        tag = next(f for f in things["list.tags"]["anyOf"] if f.get("type") == "object")["properties"]["append"]["items"]
        self.assertEqual(tag, {"type": "string", "pattern": ":"})
        # an added entry's list values are its elements too
        self.assertEqual(things["edit"]["properties"]["fields"]["properties"]["rows"]["items"], el)

    def test_section_add_ids(self):
        s = json.loads(self.out["schema/registry-section.schema.json"])
        pat = re.compile(s["$defs"]["things"]["$defs"]["edit"]["properties"]["id"]["pattern"])
        self.assertTrue(pat.match("mymod:crate"))
        for bad in ("game:crate", "kiln:crate", "MyMod:crate", "mymod:Crate", "mymod:", "mymod:a b"):
            self.assertFalse(pat.match(bad), bad)

    def test_docs_struct_doc_and_mapping(self):
        t = Tree(MINI)
        try:
            s = copy.deepcopy(MINI)
            s["fields"]["parts"]["doc"] = "The parts of a thing."
            t.write(s)
            rg.update_lock(t.root)
            (t.root / "regmap" / "common").mkdir(parents=True)
            (t.root / "regmap" / "common" / "things.json").write_text(json.dumps({"regmap": 1, "registry": "things",
                "entries": {"kind": "resource", "resourceType": "keen::Thing"},
                "rows": {"size": {"paths": ["a"], "conv": "int", "read": "worldLoad", "backend": "live"},
                         "color": {"paths": ["b"], "conv": "enum", "read": "unknown", "backend": "live", "state": "unproven", "reason": "when the game reads the color is not traced"}}}))
            md = rg.render(rg.load(t.root), rg.read_lock(t.root))["docs/kiln/modding/registries/things.md"]
            self.assertIn("The parts of a thing.", md)
            self.assertIn("| Mapping |", md)
            self.assertIn("unproven: when the game reads the color is not traced", md)
            self.assertIn("| \x60size\x60 | int 1..10 | worldLoad | number | 0.1.0 | mapped |", md)
            self.assertIn("not mapped yet", md)       # fields without a row
        finally:
            t.close()

    def test_native_carries_the_migrations(self):
        """A synthetic breaking step 0.1.0 -> 0.2.0 (test fixture only): kiln.content gets its renames in schema.g.h."""
        t = Tree()
        try:
            rg.update_lock(t.root)
            s = copy.deepcopy(MINI)
            s["version"] = "0.2.0"
            s["fields"]["length"] = s["fields"].pop("size")
            t.write(s)
            rg.retire(t.root, "things.size", "0.2.0")
            migration(t, "0.1.0", "0.2.0", ids={"game:old_thing": "game:new_thing"}, fields={"size": "length"})
            rg.update_lock(t.root)
            h = rg.render(rg.load(t.root), rg.read_lock(t.root))["native/services/content/registry/schema.g.h"]
            self.assertIn('{"things", "0.1.0", "0.2.0", true, "size", "length"},', h)
            self.assertIn('{"things", "0.1.0", "0.2.0", false, "game:old_thing", "game:new_thing"},', h)
            self.assertLess(h.index('"size", "length"'), h.index("{nullptr, nullptr, nullptr, false, nullptr, nullptr}"), "rows before the end mark")
        finally:
            t.close()

    def test_no_migration_no_rows(self):
        h = self.out["native/services/content/registry/schema.g.h"]
        self.assertIn("inline constexpr Rename kRenames[] = {\n    {nullptr, nullptr, nullptr, false, nullptr, nullptr},\n};", h)

    def test_check_finds_stale_files(self):
        rg.write_outputs(self.t.root, self.out)
        self.assertEqual(rg.stale(self.t.root, self.out), [])
        p = self.t.root / "docs/kiln/modding/registries/things.md"
        p.write_text(p.read_text() + "edited\n")
        self.assertEqual(rg.stale(self.t.root, self.out), ["docs/kiln/modding/registries/things.md"])


class Guides(unittest.TestCase):
    """A registry page ends with the hand-written sections of schema/registry/<registry>.guide.md, always the same ones."""

    def guide(self, sections=rg.GUIDE_SECTIONS, extra=""):
        return "\n\n".join(f"## {h}\n\nText of {h}." for h in sections) + extra + "\n"

    def tree(self, text):
        t = Tree()
        self.addCleanup(t.close)
        rg.update_lock(t.root)
        if text is not None:
            (t.root / "schema" / "registry" / "things.guide.md").write_text(text, encoding="utf-8")
        return t

    def test_the_page_ends_with_the_guide(self):
        t = self.tree(self.guide())
        model = rg.load(t.root)
        self.assertEqual(model.errors, [])
        md = rg.render(model, rg.read_lock(t.root))["docs/kiln/modding/registries/things.md"]
        self.assertIn("Do not edit", md)
        self.assertTrue(md.endswith("## Known limits\n\nText of Known limits.\n"), md[-120:])
        self.assertLess(md.index("## Entries"), md.index("## Edit it from a data pack"))

    def test_a_missing_or_reordered_section_is_an_error(self):
        for sections in (rg.GUIDE_SECTIONS[:-1], rg.GUIDE_SECTIONS[::-1], rg.GUIDE_SECTIONS + ("Extra",)):
            t = self.tree(self.guide(sections))
            self.assertTrue(any("things.guide.md" in e and "exactly" in e for e in rg.load(t.root).errors), sections)

    def test_a_heading_in_a_code_fence_is_no_section(self):
        t = self.tree(self.guide(extra="\n\n```md\n## Not a section\n```"))
        self.assertEqual(rg.load(t.root).errors, [])

    def test_a_guide_of_no_registry_is_an_error(self):
        t = self.tree(self.guide())
        (t.root / "schema" / "registry" / "other.guide.md").write_text(self.guide(), encoding="utf-8")
        self.assertTrue(any("other.guide.md" in e for e in rg.load(t.root).errors))

    def test_main_wants_a_guide_for_every_registry(self):
        t = self.tree(None)
        self.assertEqual(rg.missing_guides(rg.load(t.root)), [
            f"schema/registry/things.guide.md is missing: every registry page ends with the sections {', '.join(rg.GUIDE_SECTIONS)}"])

    def test_every_registry_of_this_repository_has_its_guide(self):
        model = rg.load(REPO)
        self.assertEqual(rg.missing_guides(model), [])
        self.assertEqual(model.errors, [])


class Repository(unittest.TestCase):
    def test_the_repository_is_current(self):
        """registrygen.py --check on this tree: the schemas are valid, every name is locked, the outputs are fresh."""
        self.assertEqual(rg.main(["--root", str(REPO), "--check"]), 0)

    def test_the_section_schema_has_no_empty_enum(self):
        """A registry whose every field is read-only (stations) takes no edit's field: the section schema says so with a schema
        that matches nothing, never "enum": [] (JSON Schema wants at least one value; ajv refuses to compile the whole schema,
        so kiln-manage's lint test ajv_agrees failed on the merged dev.32 tree)."""
        s = json.loads((REPO / rg.SECTION).read_text(encoding="utf-8"))

        def empties(o, at):
            if isinstance(o, dict):
                if o.get("enum") == []:
                    yield at
                for k, v in o.items():
                    yield from empties(v, f"{at}/{k}")
            elif isinstance(o, list):
                for i, v in enumerate(o):
                    yield from empties(v, f"{at}[{i}]")
        self.assertEqual(list(empties(s, "")), [])
        self.assertEqual(s["$defs"]["stations"]["$defs"]["field"].get("not"), {})

    def test_a_read_only_field_that_becomes_writable_is_additive(self):
        """dev.32 round 3 (G7): readOnly true -> false (its ops none -> set) promises more and breaks no reader."""
        old = {"kind": "bool", "applies": "now", "ops": "none", "readOnly": True}
        new = {"kind": "bool", "applies": "now", "ops": "set", "readOnly": False}
        add, brk = rg.contract_change(old, new)
        self.assertEqual(brk, [])
        self.assertIn("readOnly true -> false (now writable)", add)
        add, brk = rg.contract_change(new, old)  # writable -> read only still breaks writers
        self.assertTrue(brk)

    def test_r1_registries(self):
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        # R1's five and dev.32's; later waves add registries of their own (each pinned by its own test below)
        self.assertLessEqual({"balance", "drops", "items", "loot", "recipes", "skills", "stations", "buffs", "abilities", "world", "difficulty",
                              "limits", "lootRules", "randomLoot", "impacts"}, set(m.registries))
        for r in m.registries.values():
            for f in r.rows:
                self.assertIn(f.applies, ("now", "worldLoad", "restart"), f.qualified)
                self.assertIn(f.spec.get("joinedClient"), rg.JOINED_CLIENT, f.qualified)
        # experimental 0.x; items 0.1.1 since 31.x (block and comfort apply now: an earlier applies, additive), 0.1.2 since dev.32
        # round 2 (launch.speed, launch.lift: added fields) and 0.1.3/0.1.4 since J1c (an item's impact configs); balance 0.1.1
        # since dev.32 (altarsPerFlameLevel up to 255 with limits.maxAltars: a wider range, additive); buffs and abilities 0.1.1
        # since dev.32 round 2 (magnitude, tick.interval, length), buffs 0.1.2 since R2d (configs, the raw map: an added field);
        # skills 0.1.1 since dev.32 R3c (amount, amountPerLevel and links added), 0.1.2 since G6b (links writable); difficulty 0.1.1 since OWNER-CALLS (bounds reach
        # their value type's own limits: a wider range); round 3 (the Gate, G11): balance 0.1.2 (salvage, unlockCost.item), items
        # 0.1.6 (category, equipSlot, placedTemplate, visualTemplate: read-only fields added); G11b: items 0.1.7 (toolWear added);
        # EMBER Q2: balance 0.1.3 (aliases playerLevelMax and shroudTime: other names, additive); EMBER Q1a: items 0.1.8 (glider,
        # altarSlot, placedMaterial, placedTerrain added), balance 0.1.4 (gemSalvage, fishing added); EMBER #10: items 0.1.9 (ammunition);
        # dev.32.2 (reg-abilities): abilities 0.1.2 (each event of a kind as a list: releases ... impulses, added fields); abil-range:
        # abilities 0.1.3 (timing.* and length up to the keen::Time range: a wider range)
        self.assertEqual({n: r.version for n, r in m.registries.items()
                          if n in ("balance", "drops", "items", "loot", "recipes", "skills", "stations", "buffs", "abilities", "world", "difficulty",
                                   "limits", "lootRules", "randomLoot")},
                         {"balance": "0.1.5", "drops": "0.1.0", "items": "0.1.9", "loot": "0.1.0", "recipes": "0.1.0", "skills": "0.1.2",
                          "stations": "0.1.0", "buffs": "0.1.2", "abilities": "0.1.3", "world": "0.1.0", "difficulty": "0.1.1", "limits": "0.1.0",
                          "lootRules": "0.1.0", "randomLoot": "0.1.0"})

    def test_dev32_r3c_storage_and_skill_values(self):
        """dev.32 R3c: storage (crafting stock live since 0.2.0-dev.32.3, area deposits at once, water read-only), experimental
        0.1.1, no entry operations and each says why; skills 0.1.1 with amount, amountPerLevel (now) and links (writable since G6b).
        loot-registry: storage 0.1.2 adds loot.slots.min/max (now, serverOnly, writable: the loot chests' and loot
        containers' random loot, 0 to 255 and no other limit of Kiln's), the read-only loot.slotsCap (the container's slot count) and
        loot.disabled, held (worldLoad: the open fill never reads the flag)."""
        m = rg.load(REPO)
        st = m.registries["storage"]
        self.assertEqual(st.version, "0.1.2")
        rows = {r.path: r for r in st.rows}
        self.assertEqual({p: (r.applies, r.spec.get("readOnly", False), r.spec.get("joinedClient")) for p, r in rows.items()},
                         {"craftingStock": ("now", False, "now"), "areaDeposit": ("now", False, "now"), "water": ("restart", True, "serverOnly"),
                          "loot.disabled": ("worldLoad", False, "serverOnly"), "loot.slots.min": ("now", False, "serverOnly"),
                          "loot.slots.max": ("now", False, "serverOnly"), "loot.slotsCap": ("now", True, "serverOnly")})
        self.assertEqual((rows["loot.slots.min"].spec["type"], rows["loot.slots.min"].spec["min"], rows["loot.slots.min"].spec["max"],
                          rows["loot.slots.max"].spec["max"], rows["loot.disabled"].spec["type"]), ("int", 0, 255, 255, "bool"))
        e = st.doc["entry"]
        self.assertFalse(e["add"] or e["remove"])
        self.assertTrue(e.get("addDoc") and e.get("removeDoc"))
        sk = {r.path: r for r in m.registries["skills"].rows}
        # dev.32 G6b: links writable (a link taken away live, one added at the start; still given at a node's add)
        self.assertEqual((sk["amount"].applies, sk["amountPerLevel"].applies, sk["links"].spec.get("readOnly"), sk["links"].spec.get("ops")),
                         ("now", "now", None, "list"))
        for name in ("skills", "stations", "storage"):
            self.assertTrue(m.registries[name].doc["entry"].get("addDoc"), name)

    def test_dev32_creatures_arsenals_and_perks(self):
        """dev.32 R2a: creatures (with their arsenals) and perks, experimental 0.1.0; pets and taming read a creature's kind,
        level and faction, so kind is a read-only field and every leaf names when a joined client sees it."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        for name in ("creatures", "arsenals", "perks"):
            self.assertIn(name, m.registries)
            r = m.registries[name]
            # creatures 0.1.1: the taming fields added within the 0.1 line (dev.32 TAME review); 0.1.2 and perks 0.1.1 since round 3
            # loot-registry: creatures 0.1.3 adds the read-only loot.slotsCap (the container's slot count)
            # (G11: creatures' sight members, perks.damage's traced read time; G7: tameable and favoriteBait writable, read only ->
            # writable is additive)
            self.assertEqual((r.version, r.doc["stability"], r.doc["experimentalId"]),
                             ({"creatures": "0.1.3", "perks": "0.1.1"}.get(name, "0.1.0"), "experimental", "KILNX031"))
            # dev.32 round 3 (G6): creatures and perks take entry add (kiln.gamedata clones), arsenals none
            self.assertEqual((r.doc["entry"]["add"], r.doc["entry"]["remove"]), (name != "arsenals", False))
            self.assertEqual(bool(r.doc["entry"].get("addDoc")), name != "arsenals")
        rows = {f.qualified: f for r in m.registries.values() for f in r.rows}
        self.assertTrue(rows["creatures.kind"].read_only)
        self.assertEqual(rows["creatures.kind"].spec["values"], ["enemy", "wildlife", "animal", "villager"])
        self.assertTrue(rows["creatures.arsenal"].read_only)
        # a wild animal's taming: tameable and its favourite bait writable since dev.32 round 3 (G7; the TAME review had them read
        # only), its steps live
        self.assertFalse(rows["creatures.tameable"].read_only or rows["creatures.favoriteBait"].read_only)
        self.assertFalse(rows["creatures.tamingSteps"].read_only)
        self.assertEqual(rows["creatures.favoriteBait"].spec["registry"], "templates")
        self.assertEqual(rows["creatures.arsenal"].spec["registry"], "arsenals")
        self.assertFalse(rows["creatures.level"].read_only)
        self.assertFalse(rows["creatures.faction"].read_only)
        self.assertEqual(rows["arsenals.attacks"].ops, "list")
        self.assertEqual(rows["arsenals.attacks[].chance"].list_path, "attacks")
        # the perk damage bonus (round 3, G11: traced): the eight kinds a hit adds apply now; healing and the whole-number kinds,
        # which the game never reads from a perk, keep the cautious applies of an unproven row (never now)
        self.assertEqual(rows["perks.damage.cut"].applies, "now")
        self.assertEqual(rows["perks.damage.enabled"].applies, "now")
        self.assertEqual({k: rows["perks.damage." + k].applies for k in ("healing", "wood", "stone", "metal", "explosion")},
                         dict.fromkeys(("healing", "wood", "stone", "metal", "explosion"), "worldLoad"))
        self.assertEqual(rows["perks.value"].applies, "now")
        self.assertEqual(rows["perks.value"].spec.get("min"), -100000)

    def test_dev32_buffs_and_abilities(self):
        """dev.32's gamedata registries: experimental (KILNX031), 0.1.1 since round 2's added fields (buffs 0.1.2 since R2d's raw
        map), no raw paths, no entry add or remove, every field now."""
        m = rg.load(REPO)
        for name, version in (("buffs", "0.1.2"), ("abilities", "0.1.3")):
            r = m.registries[name]
            # buffs 0.1.2 and abilities 0.1.1 (dev.32 round 2): J1b's sound, visual effect, camera shake and noise moments, R2c's
            # length, magnitude and tick interval, R2d's raw map
            self.assertEqual((r.version, r.doc["stability"], r.doc["experimentalId"], r.doc["raw"]), (version, "experimental", "KILNX031", "refused"))
            self.assertEqual((r.doc["entry"]["add"], r.doc["entry"]["remove"]), (True, False))  # G6: kiln.gamedata clones
            self.assertTrue(all(f.applies == "now" for f in r.rows))
        self.assertLessEqual({"length", "timing.buff", "timing.cost", "timing.effect", "timing.hit", "timing.noise", "timing.release", "timing.shake",
                              "timing.sound"}, {f.path for f in m.registries["abilities"].rows})
        self.assertEqual({f.path: f.read_only for f in m.registries["buffs"].rows},
                         {"duration": False, "stacking": False, "kind": True, "saved": True, "magnitude": False, "tick.interval": False, "configs": False})
        configs = {f.path: f for f in m.registries["buffs"].rows}["configs"]
        self.assertEqual((configs.kind, configs.spec["keys"], configs.spec["tier"], configs.ops), ("map", "configId", "raw", "number"))

    def test_dev32_2_ability_events(self):
        """dev.32.2 (reg-abilities, Jace's report Appendix A Abilities): abilities 0.1.2, each event of a kind as a list in the game's
        order (index k = the k-th event of that kind), the timing fields unchanged; what each kind's consumer reads (docs/re/abilities.md
        section 14): every time, a hit's and an impulse's duration, an impulse's two pushes, a cost event's ignore mask and own costs,
        a buff event's own buff time. Every leaf now, joined clients now (the content sync), ranges the storage's own."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        r = m.registries["abilities"]
        rows = {f.path: f for f in r.rows}
        lists = ("releases", "hits", "costs", "buffs", "sounds", "effects", "shakes", "noises", "impulses")
        leaves = {"releases": ["time"], "hits": ["duration", "time"], "sounds": ["time"], "effects": ["time"], "shakes": ["time"], "noises": ["time"],
                  "costs": ["fuel", "fuelCharges", "ignore", "mana", "specialAbility", "stamina", "time"], "buffs": ["duration", "time"],
                  "impulses": ["duration", "oriented.x", "oriented.y", "oriented.z", "time", "upright.x", "upright.y", "upright.z"]}
        self.assertEqual(sorted(p for p in rows if not p.startswith("timing.") and p != "length"),
                         sorted(list(lists) + [f"{k}[].{x}" for k, xs in leaves.items() for x in xs]))
        for k in lists:
            self.assertEqual((rows[k].kind, rows[k].ops, rows[k].applies, rows[k].spec["joinedClient"]), ("list", "list", "now", "now"), k)
            self.assertIn("game's order", rows[k].spec["doc"], k)
        tmax = 9223372036
        for p, f in rows.items():
            if "[]." not in p:
                continue
            self.assertEqual((f.applies, f.spec["joinedClient"], f.read_only), ("now", "now", False), p)
            if p.endswith(".time") or p.endswith(".duration"):
                self.assertEqual((f.kind, f.spec["min"], f.spec["max"], f.spec["unit"]), ("time", 0, tmax, "s"), p)
        flt = 3.4028234663852886e+38
        for v in ("upright", "oriented"):
            for a in "xyz":
                self.assertEqual((rows[f"impulses[].{v}.{a}"].kind, rows[f"impulses[].{v}.{a}"].spec["min"], rows[f"impulses[].{v}.{a}"].spec["max"]),
                                 ("float", -flt, flt))
        self.assertEqual((rows["costs[].ignore"].kind, rows["costs[].ignore"].spec["values"]),
                         ("flags", ["stamina", "mana", "fuel", "fuelCharges", "specialAbility"]))
        for k in ("stamina", "mana", "fuel", "fuelCharges", "specialAbility"):
            self.assertEqual((rows[f"costs[].{k}"].kind, rows[f"costs[].{k}"].spec["min"], rows[f"costs[].{k}"].spec["max"]), ("int", -2147483648, 2147483647))
        regmap = json.loads((REPO / "regmap" / "common" / "abilities.json").read_text(encoding="utf-8"))["rows"]
        types = {"releases": "keen::actor::SpawnEntityEvent", "hits": "keen::actor::SpawnImpact", "costs": "keen::actor::PayUsageCost",
                 "buffs": "keen::actor::ApplyBuffEvent", "sounds": "keen::SfxNotifierEvent", "effects": "keen::VfxNotifierEvent",
                 "shakes": "keen::actor::CameraShakeEvent", "noises": "keen::actor::TriggerNoiseEvent", "impulses": "keen::actor::ImpulseEvent"}
        for k, ty in types.items():
            self.assertEqual((regmap[k]["paths"], regmap[k]["conv"], regmap[k]["backend"], regmap[k]["read"]),
                             ([f"subSequences[0].events[{ty}#*]"], "list", "live", "now"), k)
        self.assertEqual({k: regmap[f"costs[].{k}"]["config"] for k in ("stamina", "mana", "fuel", "fuelCharges", "specialAbility")},
                         {"stamina": "0x727d7f78", "mana": "0xaf236ece", "fuel": "0xc8492400", "fuelCharges": "0xe99aaff8", "specialAbility": "0x2de5f1f5"})
        self.assertEqual((regmap["buffs[].duration"]["conv"], regmap["buffs[].duration"]["config"]), ("impactConfig", "0xbee6d4a9"))
        self.assertTrue(all(row.get("clientNeeds") for p, row in regmap.items()))
        # KILN124's table names paths a mod writes: a list of every event of a kind is none (a mod names one event, "#1")
        self.assertNotIn("#*", (REPO / rg.HINTS).read_text(encoding="utf-8"))

    def test_dev32_2_ability_timing_full_range(self):
        """abil-range (owner: no arbitrary caps): timing.<kind> and length take any duration the game's keen::Time holds, as the
        event lists' times do: 0 to 9223372036 s (signed 64-bit nanoseconds in whole seconds; was 600). abilities 0.1.3 records it
        in ids.lock.json as a widened range (additive, no breaking step); negative times stay refused (min 0)."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        r = m.registries["abilities"]
        rows = {f.path: f for f in r.rows}
        tmax = 9223372036
        # the top value converts without overflow: tmax s in nanoseconds fits int64, one second more does not
        self.assertLessEqual(tmax * 10**9, 2**63 - 1)
        self.assertGreater((tmax + 1) * 10**9, 2**63 - 1)
        scalars = ["length"] + [f"timing.{k}" for k in ("release", "hit", "cost", "buff", "sound", "effect", "shake", "noise")]
        for p in scalars:
            f = rows[p]
            self.assertEqual((f.kind, f.spec["min"], f.spec["max"], f.spec["unit"], f.ops), ("time", 0, tmax, "s", "number"), p)
        self.assertEqual(r.version, "0.1.3")
        lock = rg.read_lock(REPO)["registries"]["abilities"]
        self.assertEqual(lock["version"], "0.1.3")
        self.assertEqual(lock["history"][-1], {"version": "0.1.3"})  # not a breaking step
        for p in scalars:
            self.assertEqual((lock["fields"][p]["min"], lock["fields"][p]["max"]), (0, tmax), p)
        add, brk = rg.contract_change({"kind": "time", "min": 0, "max": 600}, {"kind": "time", "min": 0, "max": tmax})
        self.assertEqual((add, brk), ([f"max 600 -> {tmax}"], []))
        self.assertEqual(rg.lock_errors(m, rg.read_lock(REPO)), [])

    def test_dev32_impacts_and_launch(self):
        """dev.32 round 2: impacts (projectiles and areas, over templates), experimental 0.1.0, its kind read-only and its trait;
        items.launch.* (the launching item's speed) added to items within the 0.1 line."""
        m = rg.load(REPO)
        r = m.registries["impacts"]
        # impacts 0.1.1 (dev.32 J1c): radius and gravity
        self.assertEqual((r.version, r.doc["stability"], r.doc["experimentalId"], r.doc["raw"]), ("0.1.1", "experimental", "KILNX031", "allowed"))
        # G6: entry add (kiln.gamedata template clones), never remove
        self.assertEqual((r.doc["entry"]["add"], r.doc["entry"]["remove"], bool(r.doc["entry"].get("addDoc")), bool(r.doc["entry"].get("removeDoc"))),
                         (True, False, True, True))
        self.assertEqual(set(r.doc["traits"]), {"projectile", "area"})
        rows = {f.path: f for f in r.rows}
        self.assertEqual(sorted(rows), ["gravity", "kind", "lifetime", "pushBack", "radius"])
        self.assertTrue(rows["kind"].read_only and not rows["lifetime"].read_only and not rows["pushBack"].read_only)
        self.assertTrue(all(f.applies == "now" for f in r.rows))
        items = {f.path: f for f in m.registries["items"].rows}
        self.assertEqual((items["launch.speed"].kind, items["launch.lift"].kind, items["launch.speed"].applies), ("float", "float", "now"))

    def test_dev32_item_configs(self):
        """dev.32 J1c: an item's impact configs as items fields (items 0.1.3): a gem's damage (a number: whole on this build, so a
        float with not_exact) and debuff time, a buff's time, the bonuses and restores; all read when the item's effect starts."""
        m = rg.load(REPO)
        items = {f.path: f for f in m.registries["items"].rows}
        want = {"gem.damage": "float", "gem.debuffDuration": "time", "buff.duration": "time", "bonus.health": "float", "bonus.stamina": "float",
                "bonus.mana": "float", "bonus.healthRegen": "float", "bonus.staminaRegen": "float", "bonus.manaRegen": "float",
                "bonus.meleeDamage": "float", "bonus.rangedDamage": "float", "bonus.magicDamage": "float", "restore.health": "float",
                "restore.mana": "float", "gem.debuffDamageMod": "float", "bonus.movement": "float", "bonus.attribute": "float",
                "restore.healthShare": "float", "restore.manaGain": "float",
                "bonus.fellDamage": "float"}  # TM2 (owner): the Fog Elixir's damage against the Fell, items 0.1.5
        self.assertEqual({k: items[k].kind for k in want}, want)
        self.assertTrue(all(items[k].applies == "now" and not items[k].read_only for k in want))
        self.assertEqual(m.registries["items"].version, "0.1.9")

    def test_round3_g11_registries_and_fields(self):
        """Round 3 (the Gate, G11): the spawns registry; the materials registries (building and terrain materials: hardness, health, breaks and
        blocksPerLoot at restart through the boot back-end, the loot item read-only, every field server-only, experimental
        0.1.0, no entry add or remove), balance's salvage and unlockCost.item, items' read-only category, equipSlot, placed and
        visual templates, and creatures' sight members."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        rows = {f.qualified: f for r in m.registries.values() for f in r.rows}
        for reg in ("materials", "terrainMaterials"):
            r = m.registries[reg]
            self.assertEqual((r.version, r.doc["stability"], r.doc["experimentalId"], r.doc["entry"]["add"], r.doc["entry"]["remove"], r.doc["raw"]),
                             ("0.1.0", "experimental", "KILNX031", False, False, "refused"))
            self.assertEqual(sorted(f.path for f in r.rows), ["blocksPerLoot", "breaks", "hardness", "health", "loot"])
            for f in ("hardness", "health", "breaks", "blocksPerLoot"):
                self.assertEqual((rows[f"{reg}.{f}"].applies, rows[f"{reg}.{f}"].read_only, rows[f"{reg}.{f}"].spec["joinedClient"]),
                                 ("restart", False, "serverOnly"))
            self.assertTrue(rows[f"{reg}.loot"].read_only)
            self.assertEqual(rows[f"{reg}.loot"].spec["registry"], "items")
            self.assertEqual(rows[f"{reg}.hardness"].spec["values"], ["soft", "slightlyHard", "moderatelyHard", "hard", "veryHard", "unbreakable"])
            self.assertEqual(rows[f"{reg}.breaks"].spec["values"], ["none", "wood", "stone", "metal"])
            self.assertEqual((rows[f"{reg}.health"].spec["min"], rows[f"{reg}.health"].spec["max"]), (1, 1000000))
        self.assertEqual((rows["balance.salvage.start"].applies, rows["balance.salvage.end"].kind), ("restart", "int"))
        self.assertTrue(rows["balance.unlockCost.item"].read_only)
        for f in ("category", "equipSlot", "placedTemplate", "visualTemplate"):
            self.assertTrue(rows["items." + f].read_only, f)
        self.assertEqual(len(rows["items.category"].spec["values"]), 17)
        self.assertEqual(len(rows["items.equipSlot"].spec["values"]), 39)
        self.assertEqual(rows["items.placedTemplate"].spec["registry"], "templates")
        for f in ("coneAngle", "nightFactor", "waterFactor", "knownTargetFactor", "engageRangeMoving"):
            self.assertEqual((rows["creatures.sight." + f].applies, rows["creatures.sight." + f].read_only), ("now", False), f)
        # review of G11 (TM3): the game's own data has 360 on 28 creatures (180 on 50, of 538), so a 180 cap refused setting
        # what the game ships and refused relative edits above 180 per creature
        cone = rows["creatures.sight.coneAngle"].spec
        self.assertEqual((cone["min"], cone["max"], cone["unit"]), (0, 360, "degrees"))
        self.assertIn("the game's own enemies go up to 360", cone["doc"])
        # the spawns registry: the natural spawners (templates with a RandomSpawner), every field now, server-only, experimental 0.1.0
        sp = m.registries["spawns"]
        self.assertEqual((sp.version, sp.doc["experimentalId"], sp.doc["entry"]["add"], sp.doc["entry"]["remove"]), ("0.1.0", "KILNX031", False, False))
        self.assertEqual(sorted(f.path for f in sp.rows), ["amount.max", "amount.min", "despawnRange", "maxAlive", "range.max", "range.min", "respawn",
                                                           "timeout.initial", "timeout.max", "timeout.min"])
        self.assertTrue(all(f.applies == "now" and not f.read_only and f.spec["joinedClient"] == "serverOnly" for f in sp.rows))
        self.assertEqual(rows["spawns.timeout.min"].kind, "time")

    def test_ember_q1a_item_and_balance_fields(self):
        """EMBER Q1a (dev.32 jace-b1): the glider's flight values, whether a placed item takes an altar slot and the material a
        block or terrain item places (items 0.1.8); gem salvage and the fishing fight per difficulty (balance 0.1.4). The game
        reads each at use (the glide step and actor_rotation every step, the prop placement, the gem recycle, the bite), so the
        items fields apply now; the balance ones go through the boot back-end (restart) with their read time traced."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        self.assertEqual((m.registries["items"].version, m.registries["balance"].version), ("0.1.9", "0.1.5"))  # balance 0.1.5: reward families
        rows = {f.qualified: f for r in m.registries.values() for f in r.rows}
        glider = ("acceleration", "dragForward", "dragSideways", "dragVertical", "yawSpeed", "pitchSpeed", "rollSpeed")
        for k in glider:
            r = rows["items.glider." + k]
            self.assertEqual((r.kind, r.applies, r.read_only, r.spec["joinedClient"]), ("float", "now", False, "now"), k)
        for k in ("dragForward", "dragSideways", "dragVertical"):  # a negative drag grows the speed each step without end
            self.assertEqual(rows["items.glider." + k].spec["min"], 0, k)
        self.assertEqual((rows["items.altarSlot"].kind, rows["items.altarSlot"].applies, rows["items.altarSlot"].read_only), ("bool", "now", False))
        for k, reg in (("placedMaterial", "materials"), ("placedTerrain", "terrainMaterials")):
            r = rows["items." + k]
            self.assertEqual((r.kind, r.spec["registry"], r.read_only, r.spec.get("optional")), ("ref", reg, True, True), k)
        self.assertEqual((rows["balance.gemSalvage"].kind, rows["balance.gemSalvage"].applies), ("float", "restart"))
        for d in ("veryEasy", "easy", "normal", "hard", "veryHard"):
            got = {k: rows[f"balance.fishing.{d}.{k}"].kind for k in ("advancedMinigame", "fewerRounds", "rodStrength", "rodEndurance", "quickTimeEvents")}
            self.assertEqual(got, {"advancedMinigame": "bool", "fewerRounds": "int", "rodStrength": "float", "rodEndurance": "float",
                                   "quickTimeEvents": "float"}, d)
            self.assertEqual(rows[f"balance.fishing.{d}.fewerRounds"].spec["max"], 255, d)  # one byte in the game
        common = REPO / "regmap" / "common"
        items = json.loads((common / "items.json").read_text(encoding="utf-8"))["rows"]
        balance = json.loads((common / "balance.json").read_text(encoding="utf-8"))["rows"]
        for k in glider + ("altarSlot",):
            row = items["glider." + k if k != "altarSlot" else k]
            self.assertEqual((row["read"], row["backend"], row.get("clientNeeds")), ("now", "live", True), k)
        self.assertEqual((items["placedMaterial"]["numRange"], items["placedTerrain"]["numRange"]), ([128, 255], [0, 127]))
        self.assertEqual((balance["gemSalvage"]["read"], balance["gemSalvage"]["backend"]), ("now", "boot"))
        self.assertEqual(balance["fishing.hard.rodStrength"]["paths"], ["fishingDifficultySettings.settingsPerDifficulty[3].rodStrengthFactor"])

    def test_ember_10_ammunition_and_component_selectors(self):
        """EMBER #10 (dev.32 jace-b1): items.ammunition, read-only, the kind of ammunition an item is or shoots (items 0.1.9); a
        selector's has / hasNot name a template's components ("component:<kind>") in the registries whose entries are templates,
        and the data section's schema and the registries' pages say so."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        self.assertEqual(m.registries["items"].version, "0.1.9")
        ammo = {f.path: f for f in m.registries["items"].rows}["ammunition"]
        self.assertEqual((ammo.kind, ammo.read_only, ammo.applies, ammo.spec["values"], ammo.spec["typeName"]),
                         ("enum", True, "now", ["none", "arrow", "spell", "fishingBait"], "RegistryAmmunition"))
        row = json.loads((REPO / "regmap" / "common" / "items.json").read_text(encoding="utf-8"))["rows"]["ammunition"]
        self.assertEqual((row["paths"], row["backend"], row["values"]["none"]), (["ammunitionType"], "none", "Invalid"))
        section = json.loads((REPO / "schema" / "registry-section.schema.json").read_text(encoding="utf-8"))
        self.assertIn("component:<kind>", json.dumps(section))
        for reg in ("storage", "creatures", "impacts", "spawns"):
            page = (REPO / "docs" / "kiln" / "modding" / "registries" / f"{reg}.md").read_text(encoding="utf-8")
            self.assertIn("component:", page, reg)

    def test_ember_6_balance_read_times_are_traced(self):
        """EMBER #6 (dev.32 jace-b1): the game reads these balance fields from the resident table at each use (getters that take
        the BalancingRegistry and read the member at each call: docs/re/content.md section 15), so their rows say read now; they
        still bind through the boot back-end (applies restart) until the table has a live back-end. The untraced ones stay
        restart."""
        rows = json.loads((REPO / "regmap" / "common" / "balance.json").read_text(encoding="utf-8"))["rows"]
        traced = ["xpPerLevel", "xpCurve.start", "xpCurve.end", "xpCurve.levelMax", "xpCurve.seed", "xpCurve.fromKnowledge", "levelCap",
                  "skillPointsPerLevel", "altarsPerFlameLevel", "fogResistance.base", "fogResistance.perFlameLevel", "durability.start",
                  "durability.growth", "unlockCost.seed", "unlockCost.creep", "unlockCost.weapons", "unlockCost.armor", "unlockCost.rings",
                  "salvage.start", "salvage.end", "gemSalvage"]
        traced += [f"{k}.{r}" for k in ("rarityDurability", "socketChance") for r in ("common", "uncommon", "rare", "epic", "legendary")]
        for k in traced:
            self.assertEqual((rows[k]["read"], rows[k]["backend"]), ("now", "boot"), k)
            self.assertIn("docs/re/content.md section", rows[k]["evidence"], k)
        for k in ("waterSourcesPerFlameLevel", "buildzoneSizesPerAltarLevel", "unlockCost.advanced", "unlockCost.advancedFrom"):
            self.assertEqual(rows[k]["read"], "restart", k)

    def test_review_g11_spawns_max_alive_zero_is_no_limit(self):
        """Review of G11: a spawner's maxEntitiesAlive 0 is the game's "no limit" (random_spawner skips its alive cap when the
        byte is 0: server f0d824be 0x14010466b), and 583 of the 606 natural spawners hold 0 (every wolf den among them). So
        the docs never tell a mod that maxAlive 0 stops a spawner, nor build an example that keeps a 0 as it is."""
        m = rg.load(REPO)
        sp = m.registries["spawns"]
        rows = {f.path: f for f in sp.rows}
        self.assertIn("0: no limit", rows["maxAlive"].spec["doc"])
        self.assertNotIn("maxAlive", sp.doc["entry"]["removeDoc"])
        guide = (REPO / "schema" / "registry" / "spawns.guide.md").read_text(encoding="utf-8")
        self.assertNotIn('"field": "maxAlive", "op": 0', guide)
        self.assertNotIn("spawner.MaxAlive = Math.Min(spawner.MaxAlive, 2);", guide)  # a 0 (no limit) would stay 0
        readme = (REPO / "docs" / "kiln" / "modding" / "registries" / "README.md").read_text(encoding="utf-8")
        self.assertNotIn("`maxAlive: 0` stops", readme)

    def test_difficulty_presets_registry(self):
        """The four named presets, never array positions; 38 full-range settings and a read-only identity.
        Boot/restart, server outcomes: a joining client needs no local preset copy. The menu is a separate resource."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        reg = m.registries["difficultyPresets"]
        self.assertEqual((reg.type_name, reg.version, reg.doc["stability"], reg.doc["experimentalId"]),
                         ("DifficultyPreset", "0.1.0", "experimental", "KILNX031"))
        self.assertFalse(reg.doc["entry"]["add"] or reg.doc["entry"]["remove"])
        self.assertTrue(reg.doc["entry"]["addDoc"] and reg.doc["entry"]["removeDoc"])
        self.assertIn("Default, Relaxed, Hard and Survival", reg.doc["ids"]["names"])
        self.assertIn("Since 0.2.0-dev.32.2", reg.doc["doc"])
        floats = {"playerHealthFactor", "playerManaFactor", "playerStaminaFactor", "playerBodyHeatFactor", "playerDivingTimeFactor",
                  "foodBuffDurationFactor", "shroudTimeFactor", "miningDamageFactor", "plantGrowthSpeedFactor",
                  "resourceDropStackAmountFactor", "factoryProductionSpeedFactor", "perkUpgradeRecyclingFactor", "perkCostFactor",
                  "experienceCombatFactor", "experienceMiningFactor", "experienceExplorationQuestsFactor", "enemyDamageFactor",
                  "enemyHealthFactor", "enemyStaminaFactor", "enemyPerceptionRangeFactor", "bossDamageFactor", "bossHealthFactor", "threatBonus"}
        bools = {"enableDurability", "enableStarvingDebuff", "enableGliderTurbulences", "pacifyAllEnemies"}
        times = {"fromHungerToStarving", "dayTimeDuration", "nightTimeDuration"}
        enums = {"presetId": ["default", "relaxed", "hard", "survival", "custom"],
                 "tombstoneMode": ["addBackpackMaterials", "everything", "noTombstone"],
                 "weatherFrequency": ["disabled", "rare", "normal", "often"],
                 "fishingDifficulty": ["veryEasy", "easy", "normal", "hard", "veryHard"],
                 "randomSpawnerAmount": ["few", "normal", "many", "extreme", "automatic"],
                 "aggroPoolAmount": ["few", "normal", "many", "extreme"],
                 "tamingStartleRepercussion": ["keepProgress", "loseSomeProgress", "loseAllProgress"],
                 "curseModifier": ["easy", "normal", "hard"]}
        rows = {r.path: r for r in reg.rows}
        self.assertEqual(set(rows), floats | bools | times | set(enums) | {"flameLevelFogRemoval"})
        self.assertEqual(len(rows), 39)  # 38 settings plus the preset's read-only identity
        mapping = json.loads((REPO / "regmap/common/difficultyPresets.json").read_text(encoding="utf-8"))
        source = mapping["entries"]
        self.assertEqual(source, {"kind": "array", "resourceType": "keen::GameSettingsPresetsResource", "array": "presets", "name": "presetId"})
        self.assertEqual(set(mapping["rows"]), set(rows))
        for name, row in rows.items():
            with self.subTest(field=name):
                self.assertEqual((row.applies, row.spec["joinedClient"], row.read_only), ("restart", "serverOnly", name == "presetId"))
                rm = mapping["rows"][name]
                self.assertEqual((rm["paths"], rm["read"], rm["backend"], rm.get("clientNeeds", False)),
                                 (["presetId" if name == "presetId" else "settings." + name], "restart", "none" if name == "presetId" else "boot", False))
                if name in floats:
                    self.assertEqual((row.kind, row.ops, row.spec["min"], row.spec["max"]),
                                     ("float", "number", -3.4028234663852886e+38, 3.4028234663852886e+38))
                elif name in times:
                    self.assertEqual((row.kind, row.ops, row.spec["unit"], row.spec["min"], row.spec["max"]),
                                     ("time", "number", "s", -(2 ** 63) / 1e9, (2 ** 63 - 1) / 1e9))
                elif name in bools:
                    self.assertEqual((row.kind, row.ops), ("bool", "set"))
                elif name in enums:
                    self.assertEqual((row.kind, row.spec["values"]), ("enum", enums[name]))
                    self.assertEqual(rm["values"], {v: v[0].upper() + v[1:] for v in enums[name]})
                else:
                    self.assertEqual((row.kind, row.ops, row.spec["min"], row.spec["max"]), ("int", "number", 0, 255))
        self.assertEqual(rg.read_lock(REPO)["registries"]["difficultyPresets"]["id"], 46)
        # model_bytes -> gd::node_json -> leaf_json decodes the reflected enum as a string; Model::entries uses it as name.
        # Pin the id-rule half on the native array's real order and a permutation, never supplying an array-index name.
        import regmap_ids
        names = ["Relaxed", "Hard", "Default", "Survival"]
        for ordered in (names, list(reversed(names)), names[1:] + names[:1]):
            ids, notes = regmap_ids.derive("difficultyPresets", source, {}, [{"name": n} for n in ordered])
            self.assertEqual(ids, ["game:" + n.lower() for n in ordered])
            self.assertEqual(notes, [])
        cs = rg.CsWriter(m, rg.read_lock(REPO), reg).render()
        self.assertIn("public DifficultyPresetIdentity PresetId =>", cs)
        self.assertIn("Since 0.2.0-dev.32.2", cs)
        section = rg.render(m, rg.read_lock(REPO))["schema/registry-section.schema.json"]
        fields = json.loads(section)["$defs"]["difficultyPresets"]["$defs"]["field"]["enum"]
        self.assertEqual(set(fields), set(rows) - {"presetId"})

    def test_fog_registry(self):
        """48: the world's volumetric fog (rlooks sections 1 and 4): one client-only entry, five named materials (each its element of
        the game's array, never by position in Kiln's names) with density and extinction, the weather's and the barriers' extinctions;
        the height fog's two values unproven (the game overwrites them every frame)."""
        reg, rows, mapping = self.client_look(
            "fog", "Fog", 48,
            {"kind": "single", "resourceType": "keen::VolumetricFog3Resource", "resourceGuid": "55ea8659-a6c6-400f-9734-2b392524400c",
             "unnamed": "fog", "side": "client"}, unproven=("height.density", "height.extinction"))
        paths = {f"{m}.{k}": [f"materials[{i}].{g}"] for i, m in enumerate(("decorative", "dangerous", "deadly", "cloud", "trees"))
                 for k, g in (("density", "densityScale"), ("extinction", "extinction"))}
        paths.update({"weather.rain": ["rainExtinction"], "weather.snow": ["snowExtinction"], "weather.blizzard": ["blizzardExtinction"],
                      "barrier.dangerous": ["dangerousBarrierFogMaterial.extinction"], "barrier.deadly": ["deadlyBarrierFogMaterial.extinction"],
                      "height.density": ["heightFogMaterial.densityScale"], "height.extinction": ["heightFogMaterial.extinction"]})
        self.assertEqual({p: mapping["rows"][p]["paths"] for p in mapping["rows"]}, paths)
        flt = 3.4028234663852886e+38
        for name, r in rows.items():
            self.assertEqual((r.kind, r.ops, r.spec["min"], r.spec["max"], mapping["rows"][name]["conv"]), ("float", "number", -flt, flt, "float"), name)
        self.assertTrue(rg.singleton(reg))
        self.assertIn("replaces", mapping["rows"]["height.density"]["reason"])
        self.assertNotIn("height", [p.split(".")[0] for p in rows if rows[p].spec.get("readOnly")])

    def test_map_zoom_registry(self):
        """49: the map's zoom levels (rlooks sections 1 and 4): one client-only entry over the UI bundle, a list of levels with their
        scale over the game's zoom configs, written in place (no resize: each level's isoline settings are the game's)."""
        reg, rows, mapping = self.client_look(
            "mapZoom", "MapZoom", 49,
            {"kind": "single", "resourceType": "keen::FbUiBundle", "resourceGuid": "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
             "unnamed": "map_zoom", "side": "client"})
        self.assertEqual(list(rows), ["levels", "levels[].scale"])
        self.assertEqual((rows["levels"].kind, rows["levels"].ops, rows["levels"].spec["of"]["typeName"]), ("list", "list", "MapZoomLevel"))
        self.assertEqual((rows["levels[].scale"].kind, rows["levels[].scale"].spec["min"]), ("float", -3.4028234663852886e+38))
        self.assertEqual((mapping["rows"]["levels"]["paths"], mapping["rows"]["levels"]["conv"], "resize" in mapping["rows"]["levels"]),
                         (["menu.map.zoomConfigs"], "list", False))
        self.assertEqual((mapping["rows"]["levels[].scale"]["paths"], mapping["rows"]["levels[].scale"]["conv"]), (["zoomScale"], "float"))
        self.assertTrue(rg.singleton(reg))

    def test_intro_registry(self):
        """50: the start-up sequence's timing (rlooks sections 1 and 4): one client-only entry over the UI bundle, four times in
        seconds over the game's nanosecond values, the storage's full signed range."""
        reg, rows, mapping = self.client_look(
            "intro", "Intro", 50,
            {"kind": "single", "resourceType": "keen::FbUiBundle", "resourceGuid": "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
             "unnamed": "intro", "side": "client"})
        members = {"logoFade": "logoFadeDuration", "logoHold": "logoIdleDuration", "afterLogos": "postLogoDelay", "menuFade": "mainMenuFadeInDuration"}
        self.assertEqual(list(rows), list(members))
        for name, member in members.items():
            r, rm = rows[name], mapping["rows"][name]
            self.assertEqual((r.kind, r.ops, r.spec["unit"], r.spec["min"], r.spec["max"]), ("time", "number", "s", -(2 ** 63) / 1e9, (2 ** 63 - 1) / 1e9))
            self.assertEqual((rm["paths"], rm["conv"]), ([f"preGame.startUpSequence.{member}"], "time"))
        self.assertTrue(rg.singleton(reg))

    def test_map_marker_looks_registry(self):
        """51: how the map treats each kind of marker (rlooks sections 1 and 4): one entry per element of the marker registry's
        kinds, named by the kind's own 32-bit id (game:marker_<8 hex>), never its place in the list; its fast-travel action flag
        (presentation, not permission). Names: the game's text, else the icon's name, else made from the id."""
        reg, rows, mapping = self.client_look(
            "mapMarkerLooks", "MapMarkerLook", 51,
            {"kind": "array", "resourceType": "keen::MapMarkerRegistryResource", "array": "mapMarkers.values", "id": "markerId",
             "unnamed": "marker_%08x", "side": "client"})
        self.assertEqual(list(rows), ["fastTravelAction"])
        self.assertEqual((rows["fastTravelAction"].kind, rows["fastTravelAction"].ops), ("bool", "set"))
        self.assertEqual((mapping["rows"]["fastTravelAction"]["paths"], mapping["rows"]["fastTravelAction"]["conv"]), (["isFastTravelDestination"], "bool"))
        self.assertFalse(rg.singleton(reg))
        self.assertIn("not permission", rows["fastTravelAction"].spec["doc"])
        for words in ("game's text", "icon", "made from the id"):
            self.assertIn(words, reg.doc["ids"]["names"])
        # ids from the kinds' own 32-bit ids, never their positions: the same kinds in another order keep their ids
        import regmap_ids
        kinds = [0x1095684e, 0xcdaabf52, 0xa447cba3, 0x6a56c5b3]
        for order in (kinds, list(reversed(kinds))):
            ids, notes = regmap_ids.derive("mapMarkerLooks", mapping["entries"], {}, [{"guid": "", "name": "", "id": k} for k in order])
            self.assertEqual((ids, notes), ([f"game:marker_{k:08x}" for k in order], []))

    def test_movement_registry(self):
        """0.2.0-dev.32.1 (owner 11-30 1:47 am, the first of four new registries; Jace's report, Appendix A "Player"): the player
        templates' movement values. The three templates with a player's locomotion are its entries (key templates). The step
        heights, the fall damage distances and the map discovery range are read from the template at use (live, now); the slope
        angles are copied when a character is made (boot, restart, in the join's comparison); the steep floor angle and the slide
        values are read by no game code (cautious, unproven). Ranges are the storage's own (a 32-bit float), no caps of Kiln's."""
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        mv = m.registries["movement"]
        self.assertEqual((mv.version, mv.doc["stability"], mv.doc["experimentalId"], mv.doc["entry"]["add"], mv.doc["entry"]["remove"],
                          mv.doc["typeName"]), ("0.1.0", "experimental", "KILNX031", False, False, "Movement"))
        self.assertTrue(mv.doc["ids"].get("names"))
        rows = {f.path: f for f in mv.rows}
        self.assertEqual(sorted(rows), ["discoveryRange", "fallDamage.lethal", "fallDamage.start", "slide.downhillAcceleration",
                                        "slide.downhillFactor", "slide.lateralAcceleration", "slide.maxUphillSpeed", "slide.uphillAcceleration",
                                        "slope.fallDamage", "slope.sliding", "slope.slidingMaterial", "slope.steepFloor",
                                        "stepHeight.props", "stepHeight.voxels"])
        flt = 3.4028234663852886e+38
        for f, r in rows.items():
            self.assertEqual((r.kind, r.read_only, r.spec["min"], r.spec["max"]), ("float", False, -flt, flt), f)
        for f in ("stepHeight.voxels", "stepHeight.props", "fallDamage.start", "fallDamage.lethal", "discoveryRange"):
            self.assertEqual((rows[f].applies, rows[f].spec["joinedClient"], rows[f].spec["unit"]), ("now", "now", "m"), f)
        for f in ("slope.sliding", "slope.fallDamage", "slope.slidingMaterial"):
            self.assertEqual((rows[f].applies, rows[f].spec["joinedClient"], rows[f].spec["unit"]), ("restart", "restart", "degrees"), f)
        self.assertEqual((rows["slope.steepFloor"].applies, rows["slope.steepFloor"].spec["joinedClient"]), ("restart", "unknown"))
        for f in ("downhillFactor", "downhillAcceleration", "lateralAcceleration", "uphillAcceleration", "maxUphillSpeed"):
            self.assertEqual((rows["slide." + f].applies, rows["slide." + f].spec["joinedClient"]), ("worldLoad", "unknown"), f)
        self.assertIn("diameter", rows["discoveryRange"].spec["doc"])
        regmap = json.loads((REPO / "regmap" / "common" / "movement.json").read_text(encoding="utf-8"))
        self.assertEqual((regmap["entries"]["key"], regmap["entries"]["withComponent"]), ("templates", ["PlayerLocomotion"]))
        for f in ("slope.steepFloor",) + tuple("slide." + x for x in ("downhillFactor", "downhillAcceleration", "lateralAcceleration",
                                                                        "uphillAcceleration", "maxUphillSpeed")):
            self.assertEqual((regmap["rows"][f]["state"], regmap["rows"][f]["read"]), ("unproven", "unknown"), f)
            self.assertIn("no game code reads", regmap["rows"][f]["reason"])
        for f in ("slope.sliding", "slope.fallDamage", "slope.slidingMaterial"):
            self.assertEqual((regmap["rows"][f]["backend"], regmap["rows"][f].get("clientNeeds")), ("boot", True), f)
        for f in ("stepHeight.voxels", "stepHeight.props", "fallDamage.start", "fallDamage.lethal", "discoveryRange"):
            self.assertEqual((regmap["rows"][f]["backend"], regmap["rows"][f]["read"], regmap["rows"][f].get("clientNeeds")), ("live", "now", True), f)

    # 0.2.0-dev.32.2 (client-looks): registries a player's own game owns (schema side client, every field restart + localOnly, regmap
    # rows boot + clientNeeds on a client-only source). The ids are fixed by the coordinator (46 and 52 are taken elsewhere).
    def client_look(self, name, type_name, reg_id, entries, unproven=()):
        m = rg.load(REPO)
        self.assertEqual(m.errors, [])
        reg = m.registries[name]
        self.assertEqual((reg.type_name, reg.version, reg.doc["stability"], reg.doc["experimentalId"], reg.doc.get("side")),
                         (type_name, "0.1.0", "experimental", "KILNX031", "client"))
        self.assertFalse(reg.doc["entry"]["add"] or reg.doc["entry"]["remove"])
        self.assertTrue(reg.doc["entry"]["addDoc"] and reg.doc["entry"]["removeDoc"])
        for words in ("Client-authored", "after a restart", "never sent to a server or compared when a player joins",
                      "Not checked in a real game yet", "Since 0.2.0-dev.32.2"):
            self.assertIn(words, reg.doc["doc"])
        self.assertEqual(rg.read_lock(REPO)["registries"][name]["id"], reg_id)
        rows = {r.path: r for r in reg.rows}
        mapping = json.loads((REPO / "regmap" / "common" / f"{name}.json").read_text(encoding="utf-8"))
        self.assertEqual(mapping["entries"], entries)
        self.assertEqual(set(mapping["rows"]), {p for p, r in rows.items() if r.kind != "struct"})
        for path, r in rows.items():
            with self.subTest(field=path):
                self.assertEqual((r.spec.get("side"), r.spec.get("joinedClient"), r.applies, r.read_only),
                                 ("client", "localOnly", "restart", False))
                if "[]" not in path:
                    self.assertIn("Since 0.2.0-dev.32.2", r.spec.get("doc", ""))
                rm = mapping["rows"][path]
                self.assertEqual((rm["backend"], rm.get("clientNeeds")), ("boot", True))
                self.assertTrue(rm.get("evidence"))
                if path in unproven:
                    self.assertEqual((rm.get("state"), rm["read"]), ("unproven", "unknown"))
                    self.assertTrue(rm.get("reason"))
                else:
                    self.assertEqual((rm.get("state", "mapped"), rm["read"]), ("mapped", "now"))
        self.assertEqual({p for p, rm in mapping["rows"].items() if rm.get("state") == "unproven"}, set(unproven))
        out = rg.render(m, rg.read_lock(REPO))
        native = out[rg.NATIVE]
        for path in rows:
            self.assertRegex(native, rf'"{re.escape(name)}", "{re.escape(path)}",[^\n]*Side::Client, "localOnly"', path)
        cs = out[f"{rg.CS_DIR}/{rg.pascal(name)}.gen.cs"]
        self.assertIn("Since 0.2.0-dev.32.2", cs)
        self.assertEqual(cs.count('Side = "client"'), len(rows))
        page = out[f"{rg.DOCS}/{name}.md"]
        self.assertEqual(page.count("Read by game clients only."), len(rows))
        self.assertEqual(page.count("| localOnly |"), len(rows))
        return reg, rows, mapping

    def test_difficulty_ui_registry(self):
        """47: the world settings menu's slider steps (rwl section 2): one client-only entry over the UI bundle, 29 ordered float
        lists of any length (resize), the two without a located reader unproven; minutes for day, night and starving."""
        options = ["enemyDamage", "enemyHealth", "enemyStamina", "enemyPerceptionRange", "enemyAttackFrequency", "bossHealth",
                   "bossDamage", "miningXp", "questXp", "combatXp", "playerHealth", "playerStamina", "playerMana", "playerDivingTime",
                   "shroudTime", "durability", "dayTime", "nightTime", "foodDuration", "productionTime", "plantGrowTime",
                   "weaponUpgradeCost", "perkUpgradeRecyclingFactor", "worldRefreshTime", "miningDamage", "dropAmount", "starvingTime",
                   "bodyHeat", "flameLevelFogRemoval"]
        reg, rows, mapping = self.client_look(
            "difficultyUi", "DifficultyUi", 47,
            {"kind": "single", "resourceType": "keen::FbUiBundle", "resourceGuid": "46e14df6-fb8f-4f66-9463-e23b9e19e48e",
             "unnamed": "difficulty_ui", "side": "client"}, unproven=("durability", "worldRefreshTime"))
        self.assertEqual(list(rows), options)
        flt = 3.4028234663852886e+38
        for name, r in rows.items():
            el = r.spec["of"]
            self.assertEqual((r.kind, r.ops, el["type"], el["min"], el["max"]), ("list", "list", "float", -flt, flt), name)
            self.assertEqual(el.get("unit"), "min" if name in ("dayTime", "nightTime", "starvingTime") else None, name)
            rm = mapping["rows"][name]
            self.assertEqual((rm["paths"], rm["conv"], rm.get("resize")), ([f"difficultySettings.settingValues.{name}.steps"], "list", True))
        self.assertIn("Difficulty Sliders", reg.doc["ids"]["names"])
        self.assertTrue(rg.singleton(reg))
        # the settings menu's lists are not the world's settings, their bounds or the named presets
        for words in ("difficulty registry", "difficultyPresets", "minutes"):
            self.assertIn(words, reg.doc["doc"])


# dev.32 R2d (owner 11-27: "Add an open raw map too"): a raw map field, every config of an entry by the game's config id. Its
# mechanics are Kiln's (proven per build like any field); what a key means differs per program and is not proven: the raw tier.
RAW_MAP = {"type": "map", "keys": "configId", "tier": "raw", "applies": "now", "ops": "number", "doc": "Every config by its id."}


def with_map(**over):
    s = copy.deepcopy(MINI)
    s["fields"]["configs"] = {**RAW_MAP, **over}
    for k in [k for k, v in over.items() if v is None]:
        del s["fields"]["configs"][k]
    return s


class RawMaps(unittest.TestCase):
    def errors_of(self, schema):
        t = Tree(schema)
        try:
            return rg.load(t.root).errors
        finally:
            t.close()

    def test_a_raw_map_is_valid_and_locked_with_its_keys_and_tier(self):
        t = Tree(with_map())
        try:
            self.assertEqual(rg.load(t.root).errors, [])
            rg.update_lock(t.root)
            f = t.lock()["registries"]["things"]["fields"]["configs"]
            self.assertEqual({k: f[k] for k in ("kind", "keys", "tier", "applies", "ops", "readOnly")},
                             {"kind": "map", "keys": "configId", "tier": "raw", "applies": "now", "ops": "number", "readOnly": False})
        finally:
            t.close()

    def test_a_map_names_its_keys_and_is_the_raw_tier(self):
        for over, word in (({"keys": None}, "keys"), ({"keys": "name"}, "keys"), ({"tier": None}, "tier"), ({"tier": "stable"}, "tier"),
                           ({"ops": "list"}, "ops"), ({"min": 0, "max": 1}, "min"), ({"values": ["a"]}, "values")):
            errs = self.errors_of(with_map(**over))
            self.assertTrue(any("things.configs" in e and word in e for e in errs), (over, errs))
        s = copy.deepcopy(MINI)
        s["fields"]["size"]["tier"] = "raw"  # the raw tier is a map's only (a named field's meaning is always proven)
        self.assertTrue(any("things.size" in e and "tier" in e for e in self.errors_of(s)))
        s = copy.deepcopy(MINI)
        s["fields"]["parts"]["fields"]["m"] = dict(RAW_MAP)  # a top-level field only: never in a struct or a list's elements
        self.assertTrue(any("things.parts.m" in e and "map" in e for e in self.errors_of(s)))

    def test_a_tier_change_is_breaking(self):
        t = Tree(with_map())
        try:
            rg.update_lock(t.root)
            old = t.lock()["registries"]["things"]["fields"]["configs"]
            add, brk = rg.contract_change(old, dict(old, tier="advanced"))
            self.assertTrue(any("tier" in b for b in brk), (add, brk))
        finally:
            t.close()

    def test_outputs_carry_the_map_and_its_tier(self):
        t = Tree(with_map())
        try:
            rg.update_lock(t.root)
            model, lock = rg.load(t.root), t.lock()
            out = rg.render(model, lock)
            h = out["native/services/content/registry/schema.g.h"]
            self.assertIn("enum class Kind : uint8_t { Int, Float, Bool, Enum, Flags, Ref, Time, List, Struct, Map };", h)
            row = next(l for l in h.splitlines() if '"configs"' in l and "Kind::Map" in l)
            self.assertTrue(row.rstrip().endswith(", true},"), row)  # raw: the field's per-key meaning is not proven
            self.assertTrue(all(l.rstrip().endswith('"unknown"},') for l in h.splitlines() if '"size"' in l and "Kind::" in l))
            cs = out["managed/services/Kiln.Registry/Generated/Things.gen.cs"]
            self.assertIn('[RegistryField("things.configs", RegistryApplies.Now, Raw = true)]', cs)
            self.assertIn("public RegistryRawMap Configs => new(_c, ThingFields.Configs, _i);", cs)
            cat = out["managed/services/Kiln.Registry/Generated/RegistrySchema.gen.cs"]
            line = next(l for l in cat.splitlines() if '"things.configs"' in l)
            self.assertIn("RegistryFieldType.Map", line)
            self.assertIn("Raw = true", line)
            sec = json.loads(out["schema/registry-section.schema.json"])["$defs"]["things"]["$defs"]
            self.assertNotIn("configs", sec["field"]["enum"])  # one key at a time, never the whole map
            pat = re.compile(sec["fieldKey"]["pattern"])
            for good in ("configs.0x765574f2", "configs.0x765574F2"):
                self.assertTrue(pat.match(good), good)
            for bad in ("configs", "configs.765574f2", "configs.0x", "configs.0x1234567890", "configs.WaitTime", "size.0x765574f2"):
                self.assertFalse(pat.match(bad), bad)
            md = out["docs/kiln/modding/registries/things.md"]
            self.assertIn("| `configs` | map: config id (0x and 8 hex digits) to the config's own kind, raw |", md)
            self.assertIn("raw tier", md)
            hints = out["managed/Kiln.Analyzers/src/Kiln.Analyzers/RegistryHints.g.cs"]
            self.assertNotIn("things.configs", hints)  # KILN124 points at the stable tier: never at a raw map
        finally:
            t.close()



class Aliases(unittest.TestCase):
    """EMBER Q2 (0.2.0-dev.32.1): a registry's other names of fields (schema "aliases"). A leaf alias names one scalar field, a
    struct alias every leaf of a struct at the registry's root under its own name. registrygen checks them and carries them
    into every output: kiln.content's table (ir.cpp reads an alias as its field), the data section's field names, a C#
    property, RegistrySchema.Find and the registry's page."""

    @staticmethod
    def schema(**extra):
        s = copy.deepcopy(MINI)
        s["aliases"] = {"bigness": {"of": "size", "doc": "Size by another word.", "since": "0.1.0"},
                        "pieces": {"of": "parts", "doc": "Parts by another word.", "since": "0.1.0"}}
        s["aliases"].update(extra)
        return s

    def errors_of(self, schema):
        t = Tree(schema)
        try:
            return rg.load(t.root).errors
        finally:
            t.close()

    def test_aliases_reach_every_output(self):
        t = Tree(self.schema())
        try:
            model = rg.load(t.root)
            self.assertEqual(model.errors, [])
            rg.update_lock(t.root)
            lock = t.lock()
            self.assertEqual(rg.alias_rows(model.registries["things"]), [("bigness", "size"), ("pieces.a", "parts.a"), ("pieces.b", "parts.b")])
            native = rg.render_native(model, lock)
            for row in ('{"things", "bigness", "size"},', '{"things", "pieces.a", "parts.a"},', '{"things", "pieces.b", "parts.b"},'):
                self.assertIn(row, native)
            self.assertIn("inline constexpr Alias kAliases[] = {", native)
            names = json.loads(rg.render_section(model, lock))["$defs"]["things"]["$defs"]["field"]["enum"]
            for n in ("size", "bigness", "pieces.a", "pieces.b"):
                self.assertIn(n, names)
            cs = rg.CsWriter(model, lock, model.registries["things"]).render()
            self.assertIn("    public int Bigness { get => RegistryCells.Int(_c, ThingFields.Size, _i); set => RegistryCells.Set(_c, ThingFields.Size, _i, value); }", cs)
            self.assertIn("    public ThingParts Pieces => new(_c, _i);", cs)
            self.assertIn("Size by another word.", cs)
            self.assertEqual(cs.count('[RegistryField("things.size", RegistryApplies.WorldLoad)]'), 1)  # the field's own property only
            cat = rg.render_cs_catalog(model, lock)
            self.assertIn('["things.bigness"] = "things.size",', cat)
            self.assertIn('["things.pieces.a"] = "things.parts.a",', cat)
            doc = rg.render_doc(model, lock, model.registries["things"])
            self.assertIn("## Other names", doc)
            self.assertIn("| `bigness` | `size` | 0.1.0 | Size by another word. |", doc)
            self.assertIn("| `pieces` | `parts` (`pieces.a`, `pieces.b`) | 0.1.0 | Parts by another word. |", doc)
        finally:
            t.close()

    def test_a_registry_without_aliases_has_none(self):
        t = Tree()
        try:
            model = rg.load(t.root)
            rg.update_lock(t.root)
            native = rg.render_native(model, t.lock())
            self.assertIn("inline constexpr Alias kAliases[] = {\n    {nullptr, nullptr, nullptr},\n};", native)
            self.assertNotIn("## Other names", rg.render_doc(model, t.lock(), model.registries["things"]))
            self.assertIn("s_aliases = new()\n    {\n    };", rg.render_cs_catalog(model, t.lock()))
        finally:
            t.close()

    def test_bad_aliases_are_refused(self):
        cases = {
            "one lower camel case name": {"big.ness": {"of": "size", "doc": "x", "since": "0.1.0"}},
            "already has a field of that name": {"color": {"of": "size", "doc": "x", "since": "0.1.0"}},
            "names no field or struct": {"nothing": {"of": "nowhere", "doc": "x", "since": "0.1.0"}},
            "a scalar field or a struct of them": {"labels": {"of": "tags", "doc": "x", "since": "0.1.0"}},
            "a scalar field or a struct of them ": {"count": {"of": "rows[].n", "doc": "x", "since": "0.1.0"}},
            "an alias is {": {"plain": "size"},
            "an alias is {\"of\"": {"nodoc": {"of": "size", "since": "0.1.0"}},
            "is after the schema's version": {"later": {"of": "size", "doc": "x", "since": "0.2.0"}},
        }
        for why, alias in cases.items():
            s = copy.deepcopy(MINI)
            s["aliases"] = alias
            errs = self.errors_of(s)
            self.assertTrue(any(why.strip() in e for e in errs), f"{why}: {errs}")
        s = copy.deepcopy(MINI)
        s["aliases"] = ["size"]
        self.assertTrue(any("aliases is an object" in e for e in self.errors_of(s)))

    def test_an_alias_never_reuses_a_retired_name(self):
        t = Tree()
        try:
            rg.update_lock(t.root)
            lock = t.lock()
            lock["registries"]["things"]["retired"]["bigness"] = {"id": 99, "since": "0.1.0", "retiredIn": "0.2.0"}
            (t.root / "schema" / "registry" / "ids.lock.json").write_text(json.dumps(lock))
            t.write(self.schema())
            refuse, _ = rg.transition(rg.load(t.root), rg.read_lock(t.root))
            self.assertTrue(any("bigness" in e and "retired" in e for e in refuse), refuse)
        finally:
            t.close()


if __name__ == "__main__":
    unittest.main(verbosity=1)
