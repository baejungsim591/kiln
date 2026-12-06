#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to an isolated build directory}"
out=$KILN_OUT/ui-host-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -ffunction-sections -fdata-sections -fsanitize=address,undefined \
    -I"$here/game_host" -I"$here/stubs" -I"$here/../../../core/abi" \
    "$here/game_retire_host_test.cpp" -Wl,--gc-sections -o "$out/game_retire_host_test"
"$out/game_retire_host_test"
