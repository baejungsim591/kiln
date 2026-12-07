#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The fog shader patch on a real GPU (kiln#203, DESIGN section 6 test 5). Headless, one device, nothing drawn.

G1  the game's VolumetricFog3ViewVolumePopulate module and its patched copy are both compiled with the game's own
    VolumetricFog3ViewVolumePopulateLayout (read from the installed game: needs KILN_GAME), under the Khronos validation layer
    when it is installed: no finding, no device loss.
G2  the fixture stand-in (fixtures/fog_min.spv, vanilla and patched) is dispatched with three lights at the origin, fog 1, fog 0
    and fog 0.5 (cut bytes 0, 255, 128): vanilla sums (8, 8, 8), patched (8, 0, 8 * 127/255 as the shader computes it).

  KILN_OUT=<dir> [KILN_GAME=<game folder>] [DEV=<device name part>] python3 -I native/services/ui/tests/fog_patch_gpu.py
Skipped (exit 0) with no Vulkan device (no vulkaninfo, no GPU). The device runs only these two small compute pipelines."""
import math
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import fog_patch_tools as T  # noqa: E402

# fog 0.5 is a cut of 128: the shader scales by float(255 - 128) * float32(1/255), then the light's 8
INV255 = struct.unpack("<f", struct.pack("<I", 0x3B808081))[0]
EXPECTED = (8.0, 0.0, 8 * struct.unpack("<f", struct.pack("<f", 127 * INV255))[0])


def vulkan_summary():
    try:
        r = subprocess.run(["vulkaninfo", "--summary"], capture_output=True, text=True, timeout=60)
    except (FileNotFoundError, subprocess.TimeoutExpired):
        return None
    return r.stdout if r.returncode == 0 else None


def main():
    out = T.out_dir("fog-patch-gpu")
    info = vulkan_summary()
    if info is None or "deviceName" not in info:
        print("SKIP fog_patch_gpu: no Vulkan device (vulkaninfo found none)")
        return 0
    validate = 1 if "VK_LAYER_KHRONOS_validation" in info else 0
    # libvfxgpu.so (the headless runner of the VFX shader tests) into KILN_OUT, where gpu.py looks for it
    r = subprocess.run(["bash", str(T.ROOT / "native/services/vfx/shaders/gpu/build.sh")], capture_output=True, text=True)
    if r.returncode:
        print("FAIL: libvfxgpu.so did not build:\n" + r.stdout + r.stderr)
        return 1
    exe = T.build_cli(out)
    fixture = T.HERE / "fixtures" / "fog_min.spv"
    patched = out / "patched"
    shutil.rmtree(patched, ignore_errors=True)
    patched.mkdir()
    G = T.import_gpu()
    bad = 0
    g = G.Gpu(os.environ.get("DEV", ""), validate)
    print("validation layer:", "on" if validate else "not installed (running without it)")

    # ---- G2: the fixture, dispatched
    verdicts = T.run_cli(exe, [str(fixture)], patched, out / "list-g2.txt")
    if verdicts[str(fixture)][0] != "patched":
        print("FAIL: the fixture was not patched:", verdicts)
        return 1
    # set 0 empty, set 1: b0 storage image (3D, null descriptor), b1 storage buffer (result); set 2: b0..b33 storage buffers
    sets = [[], [(3, 1, 1), (7, 1, 1)], [(7, 1, 1)] * 34]
    lid = g.layout(sets, 0)
    for b in range(34):
        g.ok(g.lib.vg_bind_buffer(lid, 2, b, -1), "null buffer")
    g.ok(g.lib.vg_bind_image(lid, 1, 0, 0, -1), "null image")
    bits_i, bits = g.buffer(16)
    light_i, light = g.buffer(52 * 3)
    res_i, res = g.buffer(16)
    bits[0:4] = struct.pack("<I", 0b111)

    def rec(color, flags):
        r = bytearray(52)
        r[0:12] = struct.pack("<3f", 0, 0, 0)
        r[16:28] = struct.pack("<3f", *color)
        r[44:48] = struct.pack("<I", flags)
        return bytes(r)

    light[0:156] = rec((1, 0, 0), 0) + rec((0, 1, 0), 0xFF00) + rec((0, 0, 1), 128 << 8)
    g.ok(g.lib.vg_bind_buffer(lid, 2, 31, bits_i), "bits")
    g.ok(g.lib.vg_bind_buffer(lid, 2, 33, light_i), "lights")
    g.ok(g.lib.vg_bind_buffer(lid, 1, 1, res_i), "result")
    got = {}
    for label, path in (("vanilla", fixture), ("patched", patched / fixture.name)):
        p = g.compute(lid, path.read_bytes(), b"cs_main", f"fixture {label}")
        res[0:16] = bytes(16)
        g.begin()
        g.lib.vg_cmd_bind_compute(p, lid)
        g.lib.vg_cmd_dispatch(1, 1, 1)
        g.submit()
        got[label] = struct.unpack("<3f", bytes(res[0:12]))
        print(f"G2 {label}: {got[label]}")
    if got["vanilla"] != (8.0, 8.0, 8.0):
        print("FAIL G2: the vanilla fixture should sum (8, 8, 8)")
        bad += 1
    if not all(math.isclose(a, b, rel_tol=1e-6, abs_tol=1e-9) for a, b in zip(got["patched"], EXPECTED)):
        print(f"FAIL G2: the patched fixture should sum {EXPECTED}")
        bad += 1

    # ---- G1: the game's module, compiled with the game's layout
    if G.have_game():
        L = G.GpcLayouts()
        gpc = L.gpc[T.POPULATE_GPC]
        pipe = [x for x in gpc["computePipelines"] if x["name"] == T.POPULATE_PIPELINE][0]
        original = L.module(T.POPULATE_GPC, pipe["computeShader"])
        src = out / "populate.spv"
        src.write_bytes(original)
        verdicts = T.run_cli(exe, [str(src)], patched, out / "list-g1.txt")
        if verdicts[str(src)][0] != "patched":
            print("FAIL G1: the game's populate module was not patched:", verdicts[str(src)])
            return 1
        lid, _, _, _ = L.build(g, T.POPULATE_GPC, T.POPULATE_LAYOUT, 0)
        for label, code in (("original", original), ("patched", (patched / "populate.spv").read_bytes())):
            g.compute(lid, code, b"cs_main", label)
            print(f"G1 {label}: {len(code)} B compiled in {g.compile_ms[label]:.1f} ms")
        # populate.spv is the game's; it stays only in KILN_OUT
        src.unlink()
    else:
        print("SKIP G1: KILN_GAME names no game folder (the game's own layout is needed)")
    findings = g.validation()
    for f in findings:
        print("VALIDATION", f)
    if validate and findings:
        bad += 1
    if g.lib.vg_lost():
        print("FAIL: device lost")
        bad += 1
    print("device:", g.info)
    print("fog_patch_gpu:", "FAILED" if bad else "OK")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
