#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""kiln.queries playable_bounds and shroud_sample (sigdb queries.playable_bounds and queries.shroud, kiln#142 G2) on
explicit, read-only executable copies.

    python3 -I native/services/queries/tests/ground_sigdb_test.py --exe <enshrouded_server.exe> --exe <enshrouded.exe>

Each copy must be one of the pinned builds below (by its build record). Checked: every pattern of queries-ground.json
matches once (a probe's inside its symbol's scope); the symbols and constants resolve to the pinned values; where the
build record already lists queries-ground (build_record.py writes it), it agrees; and breaking one pattern turns off
only the feature that needs it: the reset-box setter's turns off queries.playable_bounds alone, FogSample's and its
probes' turn off queries.shroud alone. No executable is launched or modified; the mutations change an in-memory image
only.

Pinned: the game's 2026-12-02 update (server 27094742, client 27093864), the exes this was written against. The older
recorded builds were not at hand: run this with them before relying on the features there.
"""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from peimg import Image  # noqa: E402
from sides import compose  # noqa: E402
from sigdb_check import Resolver, parse  # noqa: E402

FILE = "queries-ground.json"
BOUNDS, SHROUD = "queries.playable_bounds", "queries.shroud"
SETTER, SAMPLE = "queries/ResetBoundsSet", "queries/FogSample"
# steam build: side, then the RVAs of SETTER and SAMPLE
PINNED = {
    27094742: ("server", (0x96d160, 0xa5a6f0)),
    27093864: ("client", (0xed47b0, 0x1251130)),
}
# the same on both pinned builds
CONSTANTS = {"queries/bounds.world_min": 8, "queries/bounds.world_max": 32, "queries/fog.world": 8,
             "queries/fog.mapping": 16, "queries/fog.weights": 8, "queries/fog.out_tail": 72}


def side_of(path):
    return "server" if Path(path).name.lower() == "enshrouded_server.exe" else "client"


def doc_for(side):
    """queries-ground.json as this side composes it (the client shares the server's file)."""
    doc = {"symbols": {}, "constants": {}, "features": {}}
    found = False
    for name, d, _ in compose(side):
        if name == FILE:
            found = True
            for key in doc:
                doc[key].update(d.get(key, {}))
    assert found, f"{side}: {FILE} not composed"
    return doc


def changed(image, at):
    raw = bytearray(image.img)
    raw[at] ^= 0xFF
    out = copy.copy(image)
    out.img = bytes(raw)
    return out


class GroundSigdbTest(unittest.TestCase):
    exes = []

    @classmethod
    def setUpClass(cls):
        cls.builds = []
        for path in cls.exes:
            side = side_of(path)
            sha = hashlib.sha256(Path(path).read_bytes()).hexdigest()
            record_path = ROOT / "sigdb" / "builds" / side / f"{sha}.json"
            if not record_path.exists():
                raise AssertionError(f"{path}: no {side} build record for {sha}")
            record = json.loads(record_path.read_text())
            build = record["steam_build"]
            if PINNED.get(build, (None,))[0] != side:
                raise AssertionError(f"{path}: steam build {build} ({side}) is not pinned here")
            image = Image(path)
            doc = doc_for(side)
            cls.builds.append((side, build, image, doc, record, Resolver(image, doc).run()))

    def hits(self, image, doc, symbols, spec):
        resolver = Resolver(image, doc)
        lo, hi = resolver.text_lo, resolver.text_hi
        if "scope" in spec:
            lo = symbols[spec["scope"]["symbol"]]["rva"]
            hi = min(hi, lo + spec["scope"]["size"])
        return resolver.scan(parse(spec["pattern"])[0], lo, hi, limit=1000)

    def test_resolution(self):
        self.assertTrue(self.builds, "no executable given")
        for side, build, image, doc, record, (symbols, constants, features) in self.builds:
            with self.subTest(side=side, build=build):
                self.assertTrue(features.get(BOUNDS), (build, {n: r for n, r in symbols.items() if not r.get("ok")}))
                self.assertTrue(features.get(SHROUD), (build, {n: r for n, r in symbols.items() if not r.get("ok")}))
                for name, definition in doc["symbols"].items():
                    for spec in definition.get("find", []):
                        self.assertEqual(len(self.hits(image, doc, symbols, spec)), 1, f"{build} {name}: not unique")
                for name, want in zip((SETTER, SAMPLE), PINNED[build][1]):
                    self.assertTrue(symbols[name]["ok"], (build, name, symbols[name]))
                    self.assertEqual(symbols[name]["rva"], want, f"{build} {name}")
                    if name in record.get("symbols", {}):
                        self.assertEqual(record["symbols"][name], hex(want), f"{build} {name}: record")
                for name, want in CONSTANTS.items():
                    self.assertTrue(constants[name]["ok"], (build, name, constants[name]))
                    self.assertEqual(constants[name]["value"], want, f"{build} {name}")
                    if name in record.get("constants", {}):
                        self.assertEqual(record["constants"][name], hex(want), f"{build} {name}: record")
                listed = "queries-ground" in record.get("services", {})
                print(f"RESOLVED {side} {build}: {BOUNDS}, {SHROUD}"
                      f"{'' if listed else ' (its build record does not list queries-ground yet)'}", flush=True)

    def test_each_pattern_turns_off_only_its_feature(self):
        self.assertTrue(self.builds, "no executable given")
        for side, build, image, doc, _, (symbols, _, features) in self.builds:
            if not (features.get(BOUNDS) and features.get(SHROUD)):
                self.fail(f"{build}: both features must resolve first")
            cases = []
            for name, definition in doc["symbols"].items():
                for i, spec in enumerate(definition.get("find", [])):
                    want = (False, True) if name == SETTER else (True, False)
                    cases.append((f"{name}[{i}]", spec, want))
            self.assertEqual(len(cases), 5)  # the setter's, FogSample's, its query probe's 2 and its answer probe's
            for label, spec, (bounds_on, shroud_on) in cases:
                with self.subTest(build=build, pattern=label):
                    self.assertNotEqual(spec["pattern"].split()[0], "??", label)
                    (at,) = self.hits(image, doc, symbols, spec)
                    _, _, after = Resolver(changed(image, at), doc).run()
                    self.assertEqual((bool(after.get(BOUNDS)), bool(after.get(SHROUD))), (bounds_on, shroud_on), label)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", action="append", required=True, help="an executable copy (repeat)")
    GroundSigdbTest.exes = parser.parse_args().exe
    unittest.main(argv=[sys.argv[0]], verbosity=2)
