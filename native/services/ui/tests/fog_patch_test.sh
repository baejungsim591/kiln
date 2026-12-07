#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# The fog shader patcher (fog_patch.h) on its own: host only, no game, GPU or Wine. tests/fog_patch_game_test.py runs it over the
# installed game's modules and tests/fog_patch_gpu.py on a GPU.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/fog-patch-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../vfx/shaders" \
    "$here/fog_patch_test.cpp" "$here/../fog_patch.cpp" -o "$out/fog_patch_test"
"$out/fog_patch_test" "$here/fixtures" "$here/../../vfx/shaders/build" "$out"
# the patched fixture is valid SPIR-V (the patcher never runs spirv-val itself; its checks are what make that true)
if command -v spirv-val >/dev/null; then
    for env in vulkan1.2 vulkan1.3; do spirv-val --target-env "$env" --scalar-block-layout "$out/fog_min.patched.spv"; done
    echo "spirv-val: the patched fixture is valid (Vulkan 1.2 and 1.3)"
else
    echo "SKIP spirv-val: not installed"
fi
# the committed fixtures are what fixtures/build.sh makes of fog_min.hlsl (another glslang may differ: a note, not a failure)
if command -v glslangValidator >/dev/null; then
    mkdir -p "$out/fixtures"
    FOG_FIXTURES_OUT=$out/fixtures bash "$here/fixtures/build.sh" >/dev/null
    for f in fog_min fog_min_two_loops fog_min_high_bits fog_min_flags_in_branch; do
        cmp -s "$here/fixtures/$f.spv" "$out/fixtures/$f.spv" || echo "NOTE: fixtures/$f.spv differs from a rebuild with this glslang"
    done
fi
