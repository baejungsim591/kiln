#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Statically qualify the container loot-context seam on explicit read-only copies.

    python3 -I native/services/content/tests/loot_sigdb_test.py --server <server.exe> --client <client.exe> \
        [--also-server <server.exe>]... [--also-client <client.exe>]...

--server/--client are the pinned qualification copies (every check). Each --also-* build gets the kiln.loot v2 input
checks (LootInputsSigdbTest: the fill reads min/max/cap/players from R13's record, which the producer builds on its stack),
so the same facts are checked on every build that has content.loot_roll recorded (sigdb/builds): servers f0d824be,
d6037fd6, 3eda8e4e and clients 5d9ef2f1, 9dc2f50d, 20f1d447, 12360f80.

Requires Capstone. No executable is launched or modified; fixtures change an in-memory image only.
Control-flow checks are intraprocedural and assume calls return; they do not establish runtime reachability.
"""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import re
import sys
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools" / "sigport"))

from capstone import CS_ARCH_X86, CS_GRP_JUMP, CS_GRP_RET, CS_MODE_64, Cs  # noqa: E402
from capstone.x86_const import X86_OP_IMM, X86_OP_MEM, X86_REG_R8, X86_REG_R15, X86_REG_RSP  # noqa: E402
from defs import Tree  # noqa: E402
from peimg import Image  # noqa: E402
from sigdb_check import HOLE, WIDTH, Resolver, parse  # noqa: E402

GENERATE = "content/LootContainerGenerate"
SITE = "content/LootContextBuilt"
CALL = "@content/LootContextBuilt.call"
STACK = "content/LootStackBuilder"
FIELDS = "@content/LootContextBuilt.levels"
SYMBOLS = {GENERATE, SITE, CALL, STACK, FIELDS}
FEATURE = "content.loot_roll"
# kiln.loot v2 (the container's random-item count): the fill call, the fill and its reads of the generation inputs.
FILL_CALL = "@content/LootContextBuilt.fill"
FILL = "content/LootFill"
INPUTS = "@content/LootContextBuilt.inputs"
SLOTS_SYMBOLS = {GENERATE, SITE, FILL_CALL, FILL, INPUTS}
SLOTS_FEATURE = "content.loot_slots"
SLOTS_CONSTANTS = {
    "content/loot.inputs.min": 8,
    "content/loot.inputs.max": 9,
    "content/loot.inputs.cap": 10,
    "content/loot.inputs.players": 11,
}
CONSTANTS = {
    # d8 captures are unsigned: sign-extend this encoded displacement before adding it to RBP.
    "content/loot.context.rbp_disp8": 0x80,
    "content/loot.accepted_host.rsp": 0x3508,
    "content/loot.level.base": 0x3C0,
    "content/loot.level.offset": 0x3C4,
    "content/loot.level.range_min": 0x3C8,
    "content/loot.level.range_max": 0x3CC,
}
CANDIDATE = ("0F 11 85 6C 03 00 00 E8 ?? ?? ?? ?? "
             "48 8B 55 80 48 8D 85 A8 03 00 00 48 89 85 80 03 00 00")
PINNED = {
    "server": ("f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2",
               0x16CCB0, 0x16C1D0, 0x16B5F0, 0x16EF20, 0x1AB520),
    "client": ("5d9ef2f140b8ed49e30dbee655841b89d08baec20f799a1817e171a18a850c77",
               0x3C9170, 0x3C8690, 0x3C7AB0, 0x3CB230, 0x40A220),
}


def changed(image, edits):
    # Keep the PE layout and replace only the in-memory bytes read by Resolver.scan.
    raw = bytearray(image.img)
    for at, data in edits:
        raw[at:at + len(data)] = data
    out = copy.copy(image)
    out.img = bytes(raw)
    return out


def reachable(edges, start, stop=None):
    seen, pending = set(), [start]
    while pending:
        at = pending.pop()
        if at in seen or at == stop:
            continue
        seen.add(at)
        pending.extend(edges[at])
    return seen


def cases(side, path):
    class LootSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.sha256, cls.start, cls.builder, cls.stack, cls.modifier, cls.producer = PINNED[side]
            cls.site = cls.start + 0xDB
            cls.image = Image(path)
            cls.tree = Tree(ROOT / "sigdb" / "symbols" / (side + ".json"))
            # Isolate this optional feature, just as jump_sigdb_test.py does for the chooser.
            cls.doc = {
                "symbols": {n: d for n, d in cls.tree.doc["symbols"].items() if n in SYMBOLS},
                "constants": {n: d for n, d in cls.tree.doc["constants"].items() if n in CONSTANTS},
                "features": {n: d for n, d in cls.tree.doc["features"].items() if n == FEATURE},
            }
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()
            cls.decoder = Cs(CS_ARCH_X86, CS_MODE_64)
            cls.decoder.detail = True

        def decode(self, start, size):
            code = list(self.decoder.disasm(self.image.img[start:start + size], start))
            self.assertEqual(sum(i.size for i in code), size, "the complete selected range must decode")
            return {i.address - start: i for i in code}

        def assert_instruction(self, ins, offset, mnemonic, operands):
            self.assertIn(offset, ins, f"{offset:#x} must be an instruction boundary")
            self.assertEqual((ins[offset].mnemonic, ins[offset].op_str), (mnemonic, operands))

        def require_resolution(self):
            if not self.features.get(FEATURE):
                self.skipTest("loot signature resolution is a prerequisite (checked separately)")

        def assert_unavailable(self, edits, missing_site=False):
            symbols, constants, features = Resolver(changed(self.image, edits), self.doc).run()
            self.assertFalse(features.get(FEATURE), (symbols, constants, features))
            if missing_site:
                self.assertFalse(symbols.get(SITE, {}).get("ok"), symbols.get(SITE))

        def test_pinned_image(self):
            with path.open("rb") as stream:
                self.assertEqual(hashlib.file_digest(stream, "sha256").hexdigest(), self.sha256)
            self.assertFalse(self.tree.problems, self.tree.problems)

        def test_candidate_unique_in_complete_text(self):
            self.assertEqual(Resolver(self.image, {}).scan(parse(CANDIDATE)[0], self.image.text_va,
                             self.image.text_va + len(self.image.text)), [self.site - 12])

        def test_resolution(self):
            for name in SYMBOLS:
                with self.subTest(symbol=name):
                    result = self.symbols.get(name, {})
                    self.assertTrue(result.get("ok"), f"{side} {name}: {result or 'definition missing'}")
                    for spec in self.doc["symbols"][name]["find"]:
                        lo, hi = self.image.text_va, self.image.text_va + len(self.image.text)
                        if "scope" in spec:
                            lo = self.symbols[spec["scope"]["symbol"]]["rva"]
                            hi = min(hi, lo + spec["scope"]["size"])
                        hits = Resolver(self.image, {}).scan(parse(spec["pattern"])[0], lo, hi)
                        self.assertEqual(len(hits), 1, (name, hits))
                        if name in (GENERATE, SITE, STACK):
                            want = {GENERATE: self.start, SITE: self.site, STACK: self.stack}[name]
                            self.assertEqual(result["rva"], want)
                            self.assertEqual(hits, [want - spec.get("offset", 0)])
            self.assertTrue(self.features.get(FEATURE), f"{side} {FEATURE} missing or unavailable")
            self.assertEqual(set(self.doc["features"][FEATURE]["symbols"]), SYMBOLS)
            self.assertEqual(set(self.doc["features"][FEATURE]["constants"]), set(CONSTANTS))
            self.assertEqual(self.doc["symbols"][SITE]["find"][0]["offset"], 12)
            print(f"RESOLVED {side}: {SITE} = {self.site:#x} (container {self.start:#x} + 0xdb)", flush=True)

        def test_frame_and_field_captures(self):
            self.require_resolution()
            resolver = Resolver(self.image, self.doc)
            _, constants, _ = resolver.run()
            self.assertEqual(set(resolver.const_votes), set(CONSTANTS))
            for name, value in CONSTANTS.items():
                with self.subTest(constant=name):
                    self.assertTrue(constants[name]["ok"], constants[name])
                    self.assertEqual(constants[name]["value"], value)
                    self.assertTrue(resolver.const_votes[name], "a fixed value alone is not a capture")
                    self.assertTrue(all(v == value for v, _ in resolver.const_votes[name]))
            self.assertEqual(len(resolver.const_votes["content/loot.context.rbp_disp8"]), 2)
            encoded = constants["content/loot.context.rbp_disp8"]["value"]
            self.assertEqual(int.from_bytes(bytes([encoded]), "little", signed=True), -0x80)

        def test_container_frame_and_saved_r13(self):
            ins = self.decode(self.start, 0xED)
            for offset, mnemonic, operands in (
                (0x7, "lea", "rbp, [rsp - 0x33c8]"),
                (0xF, "mov", "eax, 0x34c8"),
                (0x19, "sub", "rsp, rax"),
                (0x4F, "lea", "rdx, [rbp - 0x80]"),
                (0x5E, "mov", "qword ptr [rsp + 0x3508], r13"),
                (0x66, "lea", "rax, [rbp - 0x40]"),
                (0x6A, "mov", "r13, qword ptr [rbp + 0x3410]"),
                (0xCA, "mov", "qword ptr [rsp + 0x20], r13"),
                (0xDB, "mov", "rdx, qword ptr [rbp - 0x80]"),
            ):
                self.assert_instruction(ins, offset, mnemonic, operands)
            self.assertEqual(ins[0x28].mnemonic, "jne")
            self.assertEqual(ins[0x28].operands[0].imm, self.start + 0x41)
            self.assertFalse([i for off, i in ins.items() if 0x41 <= off < 0xD6 and i.group(CS_GRP_JUMP)])
            # The successful branch skips the early-return epilogue at +0x33..+0x40.
            # No later write changes the frame, context argument or generation-input pointer before the call.
            for register, aliases, after in (("r13", {"r13", "r13d", "r13w", "r13b"}, 0),
                                              ("rdx", {"rdx", "edx", "dx", "dl", "dh"}, 0x4F),
                                              ("rsp", {"rsp", "esp", "sp", "spl"}, 0x41),
                                              ("rbp", {"rbp", "ebp", "bp", "bpl"}, 0x41)):
                writes = [off for off, i in ins.items() if after < off < 0xD6 and i.mnemonic != "call"
                          and any(i.reg_name(r) in aliases for r in i.regs_access()[1])]
                self.assertEqual(writes, [0x6A] if register == "r13" else [], register)
            self.assertEqual(ins[0xD6].mnemonic, "call")
            self.assertEqual(ins[0xD6].operands[0].imm, self.builder)
            self.assertEqual(ins[0xD6].address + ins[0xD6].size, self.site)

        def test_context_builder_merge_completes_before_return(self):
            ins = self.decode(self.builder, 0x189)
            self.assert_instruction(ins, 0x2D, "mov", "rbx, rdx")
            for offset in (0x12B, 0x146, 0x161):
                self.assertEqual(ins[offset].mnemonic, "call")
                self.assertEqual(ins[offset].operands[0].imm, self.modifier)
                self.assertLessEqual(offset + ins[offset].size, 0x166)
            self.assert_instruction(ins, 0x166, "mov", "rbx, qword ptr [rsp + 0x40]")
            self.assertEqual([off for off, i in ins.items() if i.group(CS_GRP_RET)], [0x188])
            edges = {}
            addresses = {i.address for i in ins.values()}
            for i in ins.values():
                successors = []
                if i.group(CS_GRP_JUMP):
                    self.assertEqual(i.operands[0].type, X86_OP_IMM)
                    successors.append(i.operands[0].imm)
                if not i.group(CS_GRP_RET) and i.mnemonic != "jmp":
                    successors.append(i.address + i.size)
                self.assertTrue(all(at in addresses for at in successors))
                edges[i.address] = successors
            self.assertEqual(reachable(edges, self.builder), addresses)
            self.assertNotIn(self.builder + 0x188, reachable(edges, self.builder, stop=self.builder + 0x166),
                             "every returning path must pass the merge-complete point")

        def test_stack_builder_reads_all_four_levels(self):
            ins = self.decode(self.stack, 0xEE)
            self.assert_instruction(ins, 0x20, "mov", "r15, r8")
            reads = {}
            for off, i in ins.items():
                for op in i.operands[1:]:
                    if op.type == X86_OP_MEM and op.mem.base in (X86_REG_R8, X86_REG_R15) and op.mem.disp >= 0x3C0:
                        self.assertEqual(op.size, 4)
                        reads[off] = (i.mnemonic, op.mem.disp)
            self.assertEqual(reads, {0x23: ("movss", 0x3CC), 0x2F: ("movss", 0x3C8),
                                     0x9B: ("movss", 0x3C4), 0xA4: ("addss", 0x3C0)})
            self.assert_instruction(ins, 0xE9, "cvttss2si", "r13d, xmm0")
            writes = [off for off, i in ins.items() if off > 0x20
                      and any(i.reg_name(r) in {"r15", "r15d", "r15w", "r15b"} for r in i.regs_access()[1])]
            self.assertEqual(writes, [])

        def test_server_world_context_provenance(self):
            # The producer's RCX is ProgramContext, passed unchanged to IterBegin. Its retained R14 survives both
            # callees to our seam; using its job storage distinguishes a host's authority from its prediction world.
            begin, job_storage = {"server": (0x663B30, 0x65BA10), "client": (0x9C7B80, 0x9BFB80)}[side]
            producer = self.decode(self.producer, 0x736)
            self.assert_instruction(producer, 0x25, "mov", "r14, rcx")
            self.assertEqual(producer[0x28].mnemonic, "call")
            self.assertEqual(producer[0x28].operands[0].imm, begin)
            iterator = self.decode(begin, 0x17)
            self.assert_instruction(iterator, 0x14, "mov", "r9, qword ptr [rcx]")
            r14 = {"r14", "r14d", "r14w", "r14b"}
            # The producer's early-return restore at +0x5b is not on the generation branch.
            for label, ins, lo, hi in (("producer", producer, 0x61, 0x731),
                                       ("container", self.decode(self.start, 0xDB), 0, 0xDB)):
                writes = [off for off, i in ins.items() if lo <= off < hi and i.mnemonic != "call"
                          and any(i.reg_name(r) in r14 for r in i.regs_access()[1])]
                self.assertEqual(writes, [], label)
            builder = self.decode(self.builder, 0x189)
            self.assert_instruction(builder, 0x10, "push", "r14")
            self.assert_instruction(builder, 0x185, "pop", "r14")
            helper = self.decode(job_storage, 5)
            self.assert_instruction(helper, 0, "mov", "rax, qword ptr [rcx + 0x30]")
            self.assert_instruction(helper, 4, "ret", "")
            names = ("items/InventoryAddItems", "@items/InventoryAddItems.fields")
            doc = {"symbols": {n: self.tree.doc["symbols"][n] for n in names},
                   "constants": {"storage.kind": self.tree.doc["constants"]["storage.kind"]}}
            symbols, constants, _ = Resolver(self.image, doc).run()
            self.assertTrue(symbols["items/JobStorage"]["ok"])
            self.assertEqual(symbols["items/JobStorage"]["rva"], job_storage)
            self.assertTrue(constants["storage.kind"]["ok"])
            self.assertEqual(constants["storage.kind"]["value"], 8)
            # Complete-text direct-call scan: no other direct origin is silently assumed for this qualified seam.
            calls, at = [], self.image.text_va
            end = self.image.text_va + len(self.image.text)
            while (at := self.image.img.find(b"\xe8", at, end - 4)) != -1:
                target = at + 5 + int.from_bytes(self.image.img[at + 1:at + 5], "little", signed=True)
                if target == self.start:
                    calls.append(at)
                at += 1
            self.assertEqual(calls, [self.producer + 0x731])

        def test_accepted_event_host_pointer_reaches_container(self):
            ins = self.decode(self.producer, 0x736)
            self.assert_instruction(ins, 0x116, "lea", "r13, [r15 + 0x14]")
            self.assert_instruction(ins, 0x120, "add", "r13, rax")
            self.assert_instruction(ins, 0x127, "mov", "edx, dword ptr [r13]")
            writes = [off for off, i in ins.items() if off >= 0x127 and i.mnemonic != "call"
                      and any(i.reg_name(r) in {"r13", "r13d", "r13w", "r13b"} for r in i.regs_access()[1])]
            self.assertEqual(writes, [], "the producer retains the accepted-event host pointer through the call")
            self.assertEqual(ins[0x731].mnemonic, "call")
            self.assertEqual(ins[0x731].operands[0].imm, self.start)
            record = json.loads((ROOT / "sigdb" / "types" / side / (self.sha256 + ".json")).read_text())
            event = [t for t in record["types"] if t.get("qualifiedName") == "keen::ecs::InteractionAcceptedEvent"]
            self.assertEqual(len(event), 1)
            fields = {f["name"]: f["offset"] for f in event[0]["fields"]}
            self.assertEqual((fields["hostEntityId"], fields["guestEntityId"]), (0xC, 8))
            self.assertEqual(fields["guestEntityId"] - fields["hostEntityId"], -4)

        def test_seam_and_guard_mutations_refuse_resolution(self):
            self.require_resolution()
            # Candidate instructions, entry frame/register setup, R13 save/load and the precise builder call.
            for offset in (0x0, 0xB, 0x10, 0x1B, 0x50, 0x60, 0x6C, 0xCA, 0xCE,
                           0xCF, 0xD6, 0xD7, 0xDB, 0xDD, 0xE0, 0xE8):
                with self.subTest(container_offset=hex(offset)):
                    at = self.start + offset
                    self.assert_unavailable([(at, bytes([self.image.img[at] ^ 1]))])
            # Captured displacements are wildcards in patterns but must not silently enable an unqualified layout.
            for at in (self.start + 0x52, self.start + 0x62, self.site + 3,
                       self.stack + 0x28, self.stack + 0x34, self.stack + 0xA0, self.stack + 0xA9):
                with self.subTest(captured_offset=hex(at)):
                    self.assert_unavailable([(at, bytes([self.image.img[at] ^ 1]))])
            for offset in (0, 0x23, 0x30, 0x9C, 0xA5):
                with self.subTest(stack_offset=hex(offset)):
                    at = self.stack + offset
                    self.assert_unavailable([(at, bytes([self.image.img[at] ^ 1]))])

        def test_missing_ambiguous_and_out_of_scope_matches(self):
            self.require_resolution()
            for name in (GENERATE, SITE, STACK):
                spec = self.doc["symbols"][name]["find"][0]
                size = parse(spec["pattern"])[2]
                at = self.symbols[name]["rva"] - spec.get("offset", 0)
                raw = self.image.img[at:at + size]
                duplicate = self.image.text_va + len(self.image.text) - size
                with self.subTest(symbol=name, fixture="missing"):
                    self.assert_unavailable([(at, b"\x90" * size)])
                with self.subTest(symbol=name, fixture="duplicate"):
                    if name != SITE:
                        self.assert_unavailable([(duplicate, raw)])
                    else:
                        symbols, _, features = Resolver(changed(self.image, [(duplicate, raw)]), self.doc).run()
                        self.assertTrue(features[FEATURE], "a similar seam elsewhere is out of scope")
                        self.assertEqual(symbols[SITE]["rva"], self.site)
                        inside = self.start + 0x80
                        self.assertLessEqual(inside + size, at)
                        self.assert_unavailable([(inside, raw)], missing_site=True)
                        self.assert_unavailable([(duplicate, raw), (self.start, b"\x90")], missing_site=True)
            # Capture-only guard probes must fail on ambiguity too, even when the public seam still matches.
            for name, source_offsets, destination in ((CALL, (0xCA,), self.start + 0x80),
                                                       (FIELDS, (0x23, 0x9B), self.stack + 0x50)):
                for spec, source in zip(self.doc["symbols"][name]["find"], source_offsets):
                    size = parse(spec["pattern"])[2]
                    base = self.start if name == CALL else self.stack
                    self.assert_unavailable([(destination, self.image.img[base + source:base + source + size])])

    LootSigdbTest.__name__ = side.title() + "LootSigdbTest"
    LootSigdbTest.__qualname__ = LootSigdbTest.__name__
    return LootSigdbTest


def input_cases(side, path):
    """kiln.loot v2 on any recorded build: R13 at the seam is the producer's input record; the fill reads its bytes."""

    class LootInputsSigdbTest(unittest.TestCase):
        @classmethod
        def setUpClass(cls):
            cls.image = Image(path)
            with path.open("rb") as stream:
                cls.sha256 = hashlib.file_digest(stream, "sha256").hexdigest()
            cls.tree = Tree(ROOT / "sigdb" / "symbols" / (side + ".json"))
            cls.doc = {
                "symbols": {n: d for n, d in cls.tree.doc["symbols"].items() if n in SYMBOLS | SLOTS_SYMBOLS},
                "constants": {n: d for n, d in cls.tree.doc["constants"].items()
                              if n in CONSTANTS or n in SLOTS_CONSTANTS},
                "features": {n: d for n, d in cls.tree.doc["features"].items() if n in (FEATURE, SLOTS_FEATURE)},
            }
            cls.symbols, cls.constants, cls.features = Resolver(cls.image, cls.doc).run()
            cls.decoder = Cs(CS_ARCH_X86, CS_MODE_64)
            cls.decoder.detail = True
            cls.start = cls.symbols[GENERATE]["rva"]
            cls.site = cls.symbols[SITE]["rva"]
            cls.fill = cls.symbols[FILL]["rva"]

        def decode(self, start, size):
            code = list(self.decoder.disasm(self.image.img[start:start + size], start))
            self.assertEqual(sum(i.size for i in code), size, "the complete selected range must decode")
            return {i.address - start: i for i in code}

        def assert_instruction(self, ins, offset, mnemonic, operands):
            self.assertIn(offset, ins, f"{offset:#x} must be an instruction boundary")
            self.assertEqual((ins[offset].mnemonic, ins[offset].op_str), (mnemonic, operands))

        def assert_unavailable(self, edits):
            symbols, constants, features = Resolver(changed(self.image, edits), self.doc).run()
            self.assertFalse(features.get(SLOTS_FEATURE), (symbols, constants, features))
            # The v1 hook does not depend on the count probes: a miss in them must leave content.loot_roll on.
            self.assertTrue(features.get(FEATURE), "kiln.loot v1 must stay available when only v2's probes fail")

        def test_recorded_build_and_resolution(self):
            record = ROOT / "sigdb" / "builds" / side / (self.sha256 + ".json")
            self.assertTrue(record.is_file(), f"{side} {self.sha256}: no build record")
            recorded = json.loads(record.read_text())
            self.assertTrue(recorded["features"].get(SLOTS_FEATURE), "the record lists the feature on")
            self.assertTrue(recorded["features"].get(FEATURE))
            self.assertTrue(self.features.get(SLOTS_FEATURE), (self.symbols, self.constants))
            self.assertTrue(self.features.get(FEATURE))
            for name in (FILL_CALL, INPUTS, FILL):
                self.assertTrue(self.symbols[name]["ok"], (name, self.symbols[name]))
            self.assertEqual(set(self.doc["features"][SLOTS_FEATURE]["symbols"]), SLOTS_SYMBOLS)
            self.assertEqual(set(self.doc["features"][SLOTS_FEATURE]["constants"]), set(SLOTS_CONSTANTS))
            # The feature keeps v1 out of its list: v1 must not depend on the count probes.
            self.assertFalse(SLOTS_SYMBOLS - {GENERATE, SITE} & set(self.doc["features"][FEATURE]["symbols"]))
            print(f"RESOLVED {side} {self.sha256[:8]}: fill {self.fill:#x}, seam {self.site:#x}", flush=True)

        def test_input_offsets_are_captured_from_the_fills_own_reads(self):
            resolver = Resolver(self.image, self.doc)
            _, constants, _ = resolver.run()
            for name, value in SLOTS_CONSTANTS.items():
                with self.subTest(constant=name):
                    self.assertTrue(constants[name]["ok"], constants[name])
                    self.assertEqual(constants[name]["value"], value)
                    self.assertTrue(resolver.const_votes[name], "a fixed value alone is not a capture")
                    self.assertTrue(all(v == value for v, _ in resolver.const_votes[name]))
            # min..players are the four bytes after the first two dwords of the record, in this order.
            self.assertEqual([SLOTS_CONSTANTS[n] for n in ("content/loot.inputs.min", "content/loot.inputs.max",
                                                           "content/loot.inputs.cap", "content/loot.inputs.players")],
                             [8, 9, 10, 11])

        def test_fill_call_passes_the_seams_r13_and_the_context(self):
            ins = self.decode(self.start, 0x270)
            call = [off for off, i in ins.items() if i.mnemonic == "call" and i.operands[0].type == X86_OP_IMM
                    and i.operands[0].imm == self.fill]
            self.assertEqual(len(call), 1, "the container has exactly one call to the fill")
            at = call[0]
            self.assertGreater(at, self.site - self.start, "the fill runs after the context-built seam")
            self.assert_instruction(ins, at - 0xE, "lea", "rax, [rbp - 0x80]")             # the context, sixth argument
            self.assert_instruction(ins, at - 0xA, "mov", "qword ptr [rsp + 0x28], rax")
            self.assert_instruction(ins, at - 0x5, "mov", "qword ptr [rsp + 0x20], r13")   # the inputs, fifth argument
            self.assertEqual(ins[at].address + ins[at].size, self.start + 0x270)
            # The seam's R13 (the generation inputs, loaded at +0x6a) is the very pointer this call passes: no
            # instruction after the load writes R13 until the call (a call preserves it, it is non-volatile), and after
            # the seam nothing but this call's setup reads it, so no other callee is handed the record.
            self.assert_instruction(ins, 0x6A, "mov", "r13, qword ptr [rbp + 0x3410]")
            aliases = {"r13", "r13d", "r13w", "r13b"}
            writes = [off for off, i in ins.items() if 0x6A < off <= at and i.mnemonic != "call"
                      and any(i.reg_name(r) in aliases for r in i.regs_access()[1])]
            self.assertEqual(writes, [], "R13 must stay the producer's input record from the seam to the fill")
            reads = [off for off, i in ins.items() if self.site - self.start <= off <= at
                     and any(i.reg_name(r) in aliases for r in i.regs_access()[0])]
            self.assertEqual(reads, [at - 0x5], "after the seam only the fill's argument setup reads R13")

        def test_fill_reads_the_four_bytes_from_its_fifth_argument(self):
            ins = self.decode(self.fill, 0x203)
            self.assert_instruction(ins, 0x1AE, "mov", "rsi, qword ptr [rbp + 0xd0]")   # fifth stack argument
            for offset, text, name in ((0x1C7, "eax, byte ptr [rsi + 0xb]", "content/loot.inputs.players"),
                                       (0x1CB, "edi, byte ptr [rsi + 0xa]", "content/loot.inputs.cap"),
                                       (0x1CF, "ecx, byte ptr [rsi + 9]", "content/loot.inputs.max"),
                                       (0x1D3, "r15d, byte ptr [rsi + 8]", "content/loot.inputs.min")):
                self.assert_instruction(ins, offset, "movzx", text)
                self.assertEqual(ins[offset].operands[1].mem.disp, SLOTS_CONSTANTS[name])
            rsi = {"rsi", "esi", "si", "sil"}
            writes = [off for off, i in ins.items() if 0x1AE < off <= 0x1D3 and i.mnemonic != "call"
                      and any(i.reg_name(r) in rsi for r in i.regs_access()[1])]
            self.assertEqual(writes, [], "RSI is the input record from its load to the last read")
            # upper = min(cap, max + players - 1); no random items when upper <= 0 or upper < min.
            self.assert_instruction(ins, 0x1D8, "add", "cx, ax")                        # max + players
            self.assert_instruction(ins, 0x1E4, "lea", "eax, [rdx - 1]")
            self.assert_instruction(ins, 0x1E7, "dec", "dx")
            self.assert_instruction(ins, 0x1EA, "cmp", "eax, edi")                      # against cap
            self.assert_instruction(ins, 0x1EC, "cmovl", "di, dx")
            self.assert_instruction(ins, 0x1F0, "test", "di, di")
            self.assert_instruction(ins, 0x1F9, "cmp", "di, r15w")                      # against min
            exits = {ins[0x1C1].operands[0].imm, ins[0x1F3].operands[0].imm, ins[0x1FD].operands[0].imm}
            self.assertEqual((ins[0x1F3].mnemonic, ins[0x1FD].mnemonic), ("jle", "jl"))
            self.assertEqual(len(exits), 1, "no candidates, upper <= 0 and upper < min leave through the same exit")
            self.assertTrue(self.fill < exits.pop() < self.fill + 0x800)

        def test_context_builder_before_the_seam_never_reads_the_count_bytes(self):
            # Nothing before the seam may have used the count: the shared builder takes the record as its fifth argument and
            # reads only the scene node (+0), the level inputs and the entity fields, never +8..+0xb.
            ins = self.decode(self.start, 0xDB)
            call = ins[0xD6]
            self.assertEqual(call.mnemonic, "call")
            builder = self.decode(call.operands[0].imm, 0x189)
            self.assert_instruction(builder, 0x18, "mov", "rdi, qword ptr [rsp + 0x60]")   # the fifth argument
            rdi = {"rdi", "edi", "di", "dil"}
            disps = set()
            for off, i in builder.items():
                if off == 0x18 or (off in (0xF, 0x187) and i.mnemonic in ("push", "pop")):
                    continue
                names = {i.reg_name(r) for r in i.regs_access()[0] + i.regs_access()[1]}
                if names & rdi:
                    self.assertNotIn(i.mnemonic, ("lea", "xchg"), "no copy of the record pointer")
                    mem = [op.mem for op in i.operands if op.type == X86_OP_MEM and op.mem.base != 0]
                    self.assertEqual(len(mem), 1, f"{off:#x}: rdi only as a memory base")
                    self.assertIn(i.reg_name(mem[0].base), rdi)
                    disps.add(mem[0].disp)
            self.assertEqual(disps, {0, 4, 0x10, 0x14, 0x18, 0x20, 0x30})
            self.assertFalse(disps & {0x8, 0x9, 0xA, 0xB})

        def test_producer_builds_the_record_on_its_own_stack(self):
            # The record is the producer's stack local: only min, max, cap and players live at +8..+0xb, so a write there
            # at the seam changes nothing but this opening.
            calls, at = [], self.image.text_va
            end = self.image.text_va + len(self.image.text)
            while (at := self.image.img.find(b"\xe8", at, end - 4)) != -1:
                if at + 5 + int.from_bytes(self.image.img[at + 1:at + 5], "little", signed=True) == self.start:
                    calls.append(at)
                at += 1
            self.assertEqual(len(calls), 1, "the container has one direct caller")
            producer = calls[0] - 0x731
            ins = self.decode(producer, 0x736)
            self.assert_instruction(ins, 0x718, "lea", "rax, [rsp + 0x38]")             # the record, 0x38 above RSP
            self.assert_instruction(ins, 0x72C, "mov", "qword ptr [rsp + 0x20], rax")   # as the fifth argument
            self.assertEqual(ins[0x731].operands[0].imm, self.start)
            base = 0x38
            self.assert_instruction(ins, 0x305, "mov", "dword ptr [rsp + 0x40], 0x1010101")  # defaults: 1, 1, 1, 1

            def before(offset):
                return ins[max(o for o in ins if o < offset)]

            for offset, disp, source in ((0x3BC, 0x40, "eax, byte ptr [rcx]"),            # min = RandomLootSlotCount byte 0
                                         (0x3C4, 0x41, "eax, byte ptr [rcx + 1]"),        # max = byte 1
                                         (0x3CC, 0x42, "eax, byte ptr [rcx + 1]"),        # cap = byte 1 ...
                                         (0x3D4, 0x42, "eax, byte ptr [rbx + 0x52]")):    # ... then the container's slot count
                self.assertEqual(ins[offset].op_str, f"byte ptr [rsp + {disp:#x}], al")
                self.assertEqual((before(offset).mnemonic, before(offset).op_str), ("movzx", source))
            self.assertEqual(ins[0x400].op_str, "byte ptr [rsp + 0x43], al")           # players
            stores = sorted((off, i.operands[0].mem.disp) for off, i in ins.items()
                            if i.mnemonic == "mov" and i.operands[0].type == X86_OP_MEM and i.operands[0].size == 1
                            and i.operands[0].mem.base == X86_REG_RSP and base + 8 <= i.operands[0].mem.disp <= base + 0xB)
            self.assertEqual([d - base for _, d in stores], [8, 9, 0xA, 0xA, 0xB])
            for name, disp in (("min", 0x40), ("max", 0x41), ("cap", 0x42), ("players", 0x43)):
                self.assertEqual(SLOTS_CONSTANTS[f"content/loot.inputs.{name}"], disp - base)

        def test_mutations_and_ambiguity_turn_slots_off_but_keep_v1(self):
            fill_call = self.doc["symbols"][FILL_CALL]["find"][0]
            inputs = self.doc["symbols"][INPUTS]["find"][0]
            call_at = Resolver(self.image, {}).scan(parse(fill_call["pattern"])[0], self.start, self.start + 0x270)
            input_at = Resolver(self.image, {}).scan(parse(inputs["pattern"])[0], self.fill, self.fill + 0x1E0)
            self.assertEqual((len(call_at), len(input_at)), (1, 1))
            for base, pattern in ((call_at[0], fill_call["pattern"]), (input_at[0], inputs["pattern"])):
                fixed, n = [], 0
                for tok in re.findall(r"\{[^}]+\}|\?\?|\?|[0-9A-Fa-f]{2}", pattern):
                    hole = HOLE.fullmatch(tok)
                    if hole:
                        n += WIDTH[hole.group(2)]
                    else:
                        if not tok.startswith("?"):
                            fixed.append(n)
                        n += 1
                for position in fixed:
                    with self.subTest(at=hex(base + position)):
                        self.assert_unavailable([(base + position, bytes([self.image.img[base + position] ^ 1]))])
            # A second copy of either guard inside its scope is ambiguous, whatever the copy says.
            raw = self.image.img[input_at[0]:input_at[0] + parse(inputs["pattern"])[2]]
            self.assert_unavailable([(self.fill + 0x80, raw)])
            raw = self.image.img[call_at[0]:call_at[0] + parse(fill_call["pattern"])[2]]
            self.assert_unavailable([(self.start + 0x100, raw)])
            # A captured displacement that moved is refused: the fixed value must agree with what the code reads.
            for offset in (0x1CA, 0x1CE, 0x1D2, 0x1D7):
                with self.subTest(displacement=hex(offset)):
                    at = self.fill + offset
                    self.assert_unavailable([(at, bytes([self.image.img[at] ^ 1]))])

    LootInputsSigdbTest.__name__ = side.title() + "LootInputs" + hashlib.sha256(path.read_bytes()).hexdigest()[:8]
    LootInputsSigdbTest.__qualname__ = LootInputsSigdbTest.__name__
    return LootInputsSigdbTest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", type=Path, required=True)
    parser.add_argument("--client", type=Path, required=True)
    parser.add_argument("--also-server", type=Path, action="append", default=[])
    parser.add_argument("--also-client", type=Path, action="append", default=[])
    args = parser.parse_args()
    classes = [cases(side, path) for side, path in (("server", args.server), ("client", args.client))]
    seen = set()
    for side, paths in (("server", [args.server] + args.also_server), ("client", [args.client] + args.also_client)):
        for path in paths:
            if path.resolve() not in seen:
                seen.add(path.resolve())
                classes.append(input_cases(side, path))
    suite = unittest.TestSuite(unittest.defaultTestLoader.loadTestsFromTestCase(cls) for cls in classes)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
