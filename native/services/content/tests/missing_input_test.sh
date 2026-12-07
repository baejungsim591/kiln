#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.content: the attacks released while the held item is one this client lacks (missing_input.h, missing_input_test.cpp), on the host.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to the build directory}"
out=$KILN_OUT/content-tests
mkdir -p "$out"
echo "== missing-input-test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined "$here/missing_input_test.cpp" -o "$out/missing-input-test"
ASAN_OPTIONS=detect_leaks=0 "$out/missing-input-test"
