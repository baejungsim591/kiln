#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The fog shader patcher on every shader module of the installed game (kiln#203, DESIGN section 6 test 4).

Reads the game's shader containers through tools/kfc (read only), writes each module under KILN_OUT, runs fog_patch_cli on all of
them, and expects: exactly one module patched, volumetric_fog3's VolumetricFog3ViewVolumePopulate, valid SPIR-V (spirv-val,
Vulkan 1.3, scalar block layout) and 41 words longer; every other module not even a candidate (so left untouched). It is what
tells a game update that moved or changed the shader: the count or the verdicts differ.

  KILN_GAME=<game folder> KILN_OUT=<dir> python3 -I native/services/ui/tests/fog_patch_game_test.py
Skipped (exit 0) when KILN_GAME is not set. Never writes under KILN_GAME."""
import collections
import hashlib
import os
import shutil
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import fog_patch_tools as T  # noqa: E402


def main():
    if not os.environ.get("KILN_GAME"):
        print("SKIP fog_patch_game_test: KILN_GAME names no game folder")
        return 0
    out = T.out_dir("fog-patch-game-test")
    G = T.import_gpu()
    if not G.have_game():
        print(f"SKIP fog_patch_game_test: no enshrouded.kfc in {os.environ['KILN_GAME']}")
        return 0
    exe = T.build_cli(out)
    L = G.GpcLayouts()
    mods, patched_dir = out / "modules", out / "patched"
    for d in (mods, patched_dir):
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir()
    labels, seen = {}, {}
    for name in sorted(L.gpc):
        blob = L.code_blob(name)
        for label, start, count in T.modules_of(L.gpc[name]):
            code = blob[start:start + count]
            key = hashlib.sha1(code).hexdigest()
            if key in seen:  # one module shared by several pipelines: one file, every label
                labels[seen[key]].append(label)
                continue
            path = mods / f"{key}.spv"
            path.write_bytes(code)
            seen[key] = str(path)
            labels[str(path)] = [label]
    print(f"game: {len(L.gpc)} shader containers, {sum(len(v) for v in labels.values())} modules, {len(labels)} distinct")
    verdicts = T.run_cli(exe, sorted(labels), patched_dir, out / "list.txt")
    count = collections.Counter(v[0] for v in verdicts.values())
    print("verdicts:", dict(count))
    bad = 0
    for path, (verdict, sites, set_, binding, why) in sorted(verdicts.items()):
        if verdict not in ("patched", "not_candidate"):
            print(f"FAIL {labels[path]}: {verdict} ({why})")
            bad += 1
    patched = [p for p, v in verdicts.items() if v[0] == "patched"]
    if len(patched) != 1:
        print(f"FAIL: {len(patched)} modules patched, wanted exactly 1: {[labels[p] for p in patched]}")
        return 1
    p = patched[0]
    names = labels[p]
    ok_label = any(f":{T.POPULATE_PIPELINE}:cs:" in n for n in names)
    print(f"patched: {names} (set {verdicts[p][2]} binding {verdicts[p][3]})")
    if not ok_label:
        print(f"FAIL: the patched module is not {T.POPULATE_PIPELINE}")
        bad += 1
    before = Path(p).stat().st_size
    out_file = patched_dir / Path(p).name
    after = out_file.stat().st_size if out_file.exists() else 0
    print(f"patched module: {before} -> {after} bytes")
    if after != before + 41 * 4:
        print("FAIL: the patched module is not 41 words longer")
        bad += 1
    if len(list(patched_dir.iterdir())) != 1:
        print("FAIL: more than one module was written")
        bad += 1
    valid = T.spirv_val(out_file)
    if valid is None:
        print("SKIP spirv-val: not installed")
    elif not valid[0]:
        print("FAIL spirv-val on the patched module:", valid[1])
        bad += 1
    else:
        print("spirv-val: the patched module is valid (Vulkan 1.3, scalar block layout)")
    shutil.rmtree(mods, ignore_errors=True)  # the game's modules are not kept
    print("fog_patch_game_test:", "FAILED" if bad else "OK")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
