#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Qualify the spell preview's sigdb (combat.preview_hit, combat.preview_cast; kiln#166) on explicit, read-only executable copies.

    python3 -I native/services/abilities/tests/preview_sigdb_test.py --exe <enshrouded_server.exe> [--exe <exe> ...]

The managed preview (managed/services/Kiln.Abilities/Preview) repeats game arithmetic in C#: the crit chance helper's add
order, the magic damage helper, the attribute change, revert and recalculation and the formula interpreter, the damage
writer's add order (combat.preview_hit), and the cast builder's charge and fire times (combat.preview_cast). Each feature
is on only on a build whose code is that code. Each --exe must be one of the pinned builds below (servers 27094742,
27054986 and 26430253, clients 26430625, 27054636, 27063612 and 27093864). Checks every site on each, then that a changed
operation turns only its feature off (mutations of an in-memory image; nothing is launched or written).
"""
import argparse
import copy
import hashlib
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from defs import Tree  # noqa: E402
from peimg import Image  # noqa: E402
from sigdb_check import Resolver  # noqa: E402

FILE = ROOT / "sigdb" / "symbols" / "server.d" / "combat-preview.json"
DAMAGE = ROOT / "sigdb" / "symbols" / "server.d" / "combat-damage.json"
HIT, CAST = "combat.preview_hit", "combat.preview_cast"
SITES = ("preview/CritChance", "preview/MagicHelper", "preview/AttrApply", "preview/AttrRevert", "preview/AttrRecalc",
         "preview/AttrInterp", "preview/DamageWriter", "preview/CastSpellMods", "preview/CastScale", "preview/ItemTime")
# sha256 -> (label, rva of each name in SITES); evidence: out/spell-preview-166/RE.md (the 26430253 and 27054986 reading)
PINNED = {
    "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2":
        ("server 26430253", (0x186766, 0x17FAD0, 0x17CA7B, 0x18AB86, 0x115BB0, 0x52B10, 0x1922A8, 0x20F1EE, 0x20F3C1, 0x20E01B)),
    "d6037fd60049a7f4a596f8d5015441e27ffa8d607893ed57231d8cb1c08a3605":
        ("server 27054986", (0x189796, 0x182AD0, 0x17FA4B, 0x18E3C6, 0x117A70, 0x53970, 0x1954B8, 0x212D5E, 0x212F31, 0x211B8B)),
    # the server hotfix 27094742 keeps 27054986's code at the same addresses
    "3eda8e4e573afc5cea38620d1cc00edfc9944ccab1dc2a9fe8360dfe7c3ed956":
        ("server 27094742", (0x189796, 0x182AD0, 0x17FA4B, 0x18E3C6, 0x117A70, 0x53970, 0x1954B8, 0x212D5E, 0x212F31, 0x211B8B)),
    "5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77":
        ("client 26430625", (0x3E55A6, 0x3DE910, 0x3DB8BB, 0x3E98E6, 0x356550, 0x235CD0, 0x3F1008, 0x47696E, 0x476B41, 0x47579B)),
    # the client builds 27054636 and 27063612 share this code (and its addresses)
    "9dc2f50dbc4e1734e75bdfc1f76cba141e5013529fa2b6b3f1af04398470253c":
        ("client 27054636", (0x3EA536, 0x3E3870, 0x3E07EB, 0x3EF086, 0x35A2A0, 0x238170, 0x3F6178, 0x47C53E, 0x47C711, 0x47B36B)),
    "20f1d447dffba3f027295ce8923296305b3ca7cd3db7e582c6030b958c306e9d":
        ("client 27063612", (0x3EA536, 0x3E3870, 0x3E07EB, 0x3EF086, 0x35A2A0, 0x238170, 0x3F6178, 0x47C53E, 0x47C711, 0x47B36B)),
    "12360f808cd3116e4169269e7f8ffd012cdb37ed38956c8dbfebf3bc0bb4bc33":
        ("client 27093864", (0x3EA666, 0x3E39A0, 0x3E091B, 0x3EF1B6, 0x35A3D0, 0x2382A0, 0x3F62A8, 0x47C66E, 0x47C841, 0x47B49B)),
}


def changed(image, at, old, new):
    raw = bytearray(image.img)
    assert bytes(raw[at:at + len(old)]) == old, (hex(at), bytes(raw[at:at + len(old)]).hex(), old.hex())
    raw[at:at + len(new)] = new
    out = copy.copy(image)
    out.img = bytes(raw)
    return out


def cases(path, label, want):
    class PreviewSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            import json
            cls.image = Image(path)
            tree = Tree(ROOT / "sigdb" / "symbols" / "server.json")
            cls.problems = tree.problems
            own = json.loads(FILE.read_text())
            damage = json.loads(DAMAGE.read_text())
            # this file's definitions plus combat.damage_calc, which combat.preview_hit requires
            cls.doc = {k: {**damage.get(k, {}), **own.get(k, {})} for k in ("symbols", "constants", "features")}
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()

        def test_tree_loads(self):
            self.assertFalse(self.problems, self.problems)

        def test_sites(self):
            self.assertTrue(self.features.get(HIT), f"{label}: {HIT} off")
            self.assertTrue(self.features.get(CAST), f"{label}: {CAST} off")
            for name, rva in zip(SITES, want):
                with self.subTest(symbol=name):
                    r = self.symbols.get(name, {})
                    self.assertTrue(r.get("ok"), f"{label} {name}: {r}")
                    self.assertEqual(r["rva"], rva, f"{label} {name}")

        def features_after(self, at, old, new):
            _, _, features = Resolver(changed(self.image, at, old, new), self.doc).run()
            return features

        def test_crit_adder_order_changed(self):
            # the magic adder's id swapped for the melee one: the add order the preview repeats is not this build's
            at = want[0] + 0x153
            f = self.features_after(at, bytes.fromhex("ba1fe4f518"), bytes.fromhex("bac124a6ac"))
            self.assertFalse(f.get(HIT), f"{label}: {HIT} still on")
            self.assertTrue(f.get(CAST), f"{label}: {CAST} went off")

        def test_revert_sign_swapped(self):
            # subss -> addss on the "added" branch of the revert: the stored change would be added back
            at = want[3] + 0x21
            f = self.features_after(at, bytes.fromhex("f30f5cc6"), bytes.fromhex("f30f58c6"))
            self.assertFalse(f.get(HIT), f"{label}: {HIT} still on")
            self.assertTrue(f.get(CAST), f"{label}: {CAST} went off")

        def test_cast_scale_changed(self):
            # mulss xmm0, xmm7 (the charge time by Spell_ChargeDurationMod) -> addss: the cast builder is not this code
            at = self.image.img.find(bytes.fromhex("f30f59c7"), want[8], want[8] + 0x73)
            self.assertGreater(at, 0)
            f = self.features_after(at, bytes.fromhex("f30f59c7"), bytes.fromhex("f30f58c7"))
            self.assertFalse(f.get(CAST), f"{label}: {CAST} still on")
            self.assertTrue(f.get(HIT), f"{label}: {HIT} went off")

    PreviewSigdbTest.__name__ = PreviewSigdbTest.__qualname__ = "PreviewSigdb_" + label.replace(" ", "_")
    return PreviewSigdbTest


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--exe", action="append", required=True, help="a read-only copy of a pinned build's exe")
    args, rest = ap.parse_known_args()
    suite = unittest.TestSuite()
    for exe in args.exe:
        sha = hashlib.sha256(Path(exe).read_bytes()).hexdigest()
        if sha not in PINNED:
            print(f"preview_sigdb_test: {exe}: not a pinned build ({sha})", file=sys.stderr)
            return 2
        label, want = PINNED[sha]
        suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(cases(exe, label, want)))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
