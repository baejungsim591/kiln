#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host tests of kiln.audio (the real audio.cpp, the game layer stubbed), with ASan/UBSan:
#   KILN_OUT=<build dir> native/services/audio/tests/run.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:?set KILN_OUT}/audio-host-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" -I"$here/../../../third_party" "$here/retire_test.cpp" -o "$out/retire_test"
"$out/retire_test"
