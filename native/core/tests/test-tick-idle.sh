#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host test of KilnApi.run_idle's guard (src/tick_idle.h, since 0.2.0-dev.32.24) and tick.cpp's use of it, with ASan/UBSan
# and again with ThreadSanitizer (a world thread starts worlds while another thread runs idle fns):
#   native/core/tests/test-tick-idle.sh
# Build output: $KILN_OUT/core-tests (KILN_OUT default native/build).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/core-tests
mkdir -p "$out"
cxx=${CXX:-$(command -v clang++ || command -v g++)}
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$here/../abi" -o "$out/tick_idle_test" "$here/tick_idle_test.cpp"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread \
    -I"$here/../abi" -o "$out/tick_idle_tsan_test" "$here/tick_idle_test.cpp"
# Review regression: concurrent idle admission and the real Gate owner-retiring observer's callback drain.
for sanitizer in address,undefined thread; do
    "$cxx" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize="$sanitizer" \
        -I"$here/../abi" -I"$here/../src" -I"$here/../../third_party" \
        -o "$out/tick_idle_retire_$sanitizer" "$here/tick_idle_retire_test.cpp" "$here/../src/services/gate_core.cpp"
done
failed=0
"$out/tick_idle_test" "$here/../src/tick.cpp" || failed=1
"$out/tick_idle_tsan_test" "$here/../src/tick.cpp" || failed=1
for sanitizer in address,undefined thread; do
    for mode in concurrent retirement; do
        "$out/tick_idle_retire_$sanitizer" "$mode" || failed=1
    done
done
exit "$failed"
