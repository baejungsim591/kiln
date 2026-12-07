# SPDX-License-Identifier: MIT
"""Shared by fog_patch_game_test.py and fog_patch_gpu.py (kiln#203): builds the patcher's command, runs it, and reads the
installed game's shader modules through tools/kfc (read only; every cache and output goes under KILN_OUT)."""
import os
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
GPU_TEST = ROOT / "native/services/vfx/shaders/test"
POPULATE_GPC = "volumetric_fog3/volumetric_fog3.gpc"
POPULATE_PIPELINE = "VolumetricFog3ViewVolumePopulate"
POPULATE_LAYOUT = "VolumetricFog3ViewVolumePopulateLayout"


def out_dir(sub):
    """KILN_OUT/<sub>, made. KILN_OUT is required: kfc's type cache, the modules and the patched copies must never land in the
    repository or the game folder."""
    base = os.environ.get("KILN_OUT")
    if not base:
        sys.exit("set KILN_OUT (kfc's caches, the modules and the patched copies go there)")
    p = Path(base) / sub
    p.mkdir(parents=True, exist_ok=True)
    return p


def build_cli(out):
    """fog_patch_cli (tests/fog_patch_cli.cpp) with the sanitizers on, next to the other test output."""
    exe = out / "fog_patch_cli"
    subprocess.run(["g++", "-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", str(HERE / "fog_patch_cli.cpp"),
                    str(HERE.parent / "fog_patch.cpp"), "-o", str(exe)], check=True)
    return exe


def run_cli(exe, paths, patched_dir, listfile):
    """-> {path: (verdict, sites, set, binding, why)}"""
    listfile.write_text("".join(f"{p}\n" for p in paths))
    r = subprocess.run([str(exe), "--out", str(patched_dir), "--list", str(listfile)], capture_output=True, text=True, check=True)
    result = {}
    for line in r.stdout.splitlines():
        path, verdict, sites, set_, binding, why = line.split("\t")
        result[path] = (verdict, int(sites), set_, binding, why)
    return result


def spirv_val(path, env="vulkan1.3"):
    """None when spirv-val is not installed, else (ok, text)."""
    try:
        r = subprocess.run(["spirv-val", f"--target-env", env, "--scalar-block-layout", str(path)], capture_output=True, text=True)
    except FileNotFoundError:
        return None
    return r.returncode == 0, (r.stdout + r.stderr).strip()


def import_gpu():
    """native/services/vfx/shaders/test/gpu.py, which reads the game named by KILN_GAME and writes under KILN_OUT."""
    sys.path.insert(0, str(GPU_TEST))
    sys.path.insert(0, str(ROOT / "tools/kfc"))
    import gpu
    return gpu


def modules_of(gpc):
    """Every shader module (each variant) of one decoded GpcResource: [(label, kind, start, count)]."""
    found = []
    d = gpc["debugName"]
    for i, p in enumerate(gpc.get("computePipelines", [])):
        for vi, v in enumerate(p["computeShader"].get("variants", [])):
            r = v["strippedCode"]["range"]
            if r["count"]:
                found.append((f"{d}:c{i}:{p['name']}:cs:v{vi}", r["start"], r["count"]))
    for i, p in enumerate(gpc.get("rasterPipelines", [])):
        for stage, sh in p.items():
            if isinstance(sh, dict) and "variants" in sh:
                for vi, v in enumerate(sh["variants"]):
                    r = v["strippedCode"]["range"]
                    if r["count"]:
                        found.append((f"{d}:r{i}:{p['name']}:{stage}:v{vi}", r["start"], r["count"]))
    return found
