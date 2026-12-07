#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Rebuilds the fog patch fixtures' SPIR-V (committed next to the source; only a change to fog_min.hlsl needs this). The same
# glslang line builds all four; the files are the compiler's output as it is. Checked by tests/fog_patch_test.sh.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${FOG_FIXTURES_OUT:-$here}  # the committed files, unless the test rebuilds them elsewhere
build() {  # build <output name> [-D...]
    local name=$1; shift
    local log
    log=$(glslangValidator -D -V -S comp -e cs_main --target-env vulkan1.2 "$@" "$here/fog_min.hlsl" -o "$out/$name.spv" 2>&1) \
        || { echo "$log" >&2; return 1; }
    spirv-val --target-env vulkan1.2 --scalar-block-layout "$out/$name.spv"
    echo "$name.spv: $(stat -c %s "$out/$name.spv") bytes"
}
build fog_min
build fog_min_two_loops -DFOG_TWO_LOOPS
build fog_min_high_bits -DFOG_HIGH_BITS
build fog_min_flags_in_branch -DFOG_FLAGS_IN_BRANCH
