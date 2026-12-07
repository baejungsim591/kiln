#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# fix-gamedata-gate-writes: a mod built for the Gate's GameDataEntry.Set writes wait and land in one registry turn, and GameData
# reads land only what they can see (gamedata_gate_writes_test.cpp: the real kiln.gamedata table, Gate front end, registry and store
# over registry_live_test.cpp's made-up items), ASan/UBSan. No game process.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to the build directory}"
out=$KILN_OUT/content-tests
mkdir -p "$out"
. "$here/regmap_fixture.sh"
regmap=$(regmap_fixture "$out")  # every row of the build records ok: the back-end, not the proof
echo "== gamedata-gate-writes-test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -Wno-missing-field-initializers -D__fastcall= -ffunction-sections -fdata-sections \
    -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/host" -I"$here/.." -I"$here/../../../core/abi" -I"$here/../../../third_party" \
    -DKILN_REGMAP_DIR="\"$regmap\"" \
    "$here/gamedata_gate_writes_test.cpp" "$here/gamedata_api_host.cpp" "$here/../refl.cpp" "$here/../gear.cpp" "$here/../registry/ir.cpp" \
    "$here/../registry/compose.cpp" "$here/../registry/saves.cpp" "$here/../registry/formulas.cpp" "$here/../registry/regmap.cpp" \
    "$here/../registry/report.cpp" "$here/../registry/live_table.cpp" "$here/../code_frontend.cpp" \
    -Wl,--gc-sections -o "$out/gamedata-gate-writes-test"
ASAN_OPTIONS=detect_leaks=0 "$out/gamedata-gate-writes-test"
