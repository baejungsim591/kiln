#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.content's Pre timed part by part (pre_parts.h: the tick-stats note, the rate-limited Warn with the store lock's
# wait), over a made-up clock, on the host.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to the build directory}"
out=$KILN_OUT/content-tests
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$here/.." \
    "$here/pre_parts_test.cpp" -o "$out/pre-parts-test"
"$out/pre-parts-test"
