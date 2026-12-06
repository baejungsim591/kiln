#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Widget ABI, slider mappings, and caption/list rules; host only, no game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/widgets-test
mkdir -p "$out"
for suite in widgets list_scroll; do
    g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" \
        "$here/${suite}_test.cpp" -o "$out/${suite}_test"
    "$out/${suite}_test"
done
