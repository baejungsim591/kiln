#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.ui.native_image v1 (native_images_core.h, kiln#184): the state machine, immutable keys, the GPU frame clock rule,
# pacing and backpressure, eviction, out of memory, the world, the renderer, a registry's end, an owner's end, a fault,
# the threads (UI ids only on the UI thread) and a supply storm, under ASan/UBSan and under TSan. Host only: no game,
# GPU or Wine. The game sites (native_images_sigdb_test.py) need the 4 client copies; run.sh runs that part.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/native-images-test
mkdir -p "$out"
src=("$here/native_images_test.cpp" "$here/../native_images_core.cpp")
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -I"$here/../../../core/abi" -I"$here/.." \
    "${src[@]}" -o "$out/native_images_test"
"$out/native_images_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread -I"$here/../../../core/abi" -I"$here/.." \
    "${src[@]}" -o "$out/native_images_tsan_test"
TSAN_OPTIONS=halt_on_error=1 "$out/native_images_tsan_test"
# kiln.map's layers over these real native images (native_images_map_test.cpp: both real cores through the seam)
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -I"$here/../../../core/abi" -I"$here/.." \
    "$here/native_images_map_test.cpp" "$here/../native_images_core.cpp" -o "$out/native_images_map_test"
"$out/native_images_map_test"
