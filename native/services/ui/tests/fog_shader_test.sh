#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# The fog shader patch's Vulkan hooks (fog_shader.cpp) over a fake driver, on the host: the patch itself, the fallbacks when the
# driver refuses the patched module or pipeline, the crash marker and the off list, the switches. No game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/fog-shader-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -DVK_NO_PROTOTYPES '-D__declspec(x)=' \
    -I"$here/fog_host" -I"$here/../../../core/abi" -I"$here/../../../third_party" -I"$here/../../../third_party/imgui/vulkan-headers/include" \
    "$here/fog_shader_test.cpp" "$here/../fog_patch.cpp" -o "$out/fog_shader_test"
"$out/fog_shader_test" "$here/fixtures" "$here/../../vfx/shaders/build" "$out"
