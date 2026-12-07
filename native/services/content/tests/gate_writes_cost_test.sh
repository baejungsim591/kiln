#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# fix-gate-writes: what n per-entry Content writes of a mod built for the Gate cost the registry (time, registry turns, edits
# serialized), registry_live_test.cpp's gate_writes_cost case built at -O2 without sanitizers, as the release is. Prints the
# numbers; checks nothing (the sanitizer build of registry_live_test.sh checks the turn counts). No game process.
# gate-writes-loops: and the same writes made by a loop that reads each entry first (EntryAt, Get, then Set), gate_writes_read_loop.
#   KILN_OUT=<build dir> KILN_GATE_COST_N=100,1000,3000 KILN_GATE_LOOP_N=300,1000,3000 KILN_GD_COST_N=300,1000,3000 KILN_GD_LOOP_N=300,1000,3000 \
#     native/services/content/tests/gate_writes_cost_test.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT}"
out=$KILN_OUT/content-tests
mkdir -p "$out"
. "$here/regmap_fixture.sh"
regmap=$(regmap_fixture "$out")
echo '== gate-writes-cost-test (host, -O2)'
g++ -std=c++20 -O2 -g -Wall -Wextra -Wno-unused-function -Wno-missing-field-initializers -D__fastcall= -ffunction-sections -fdata-sections \
    -I"$here/host" -I"$here/../../../core/abi" -I"$here/../../../third_party" -DKILN_REGMAP_DIR="\"$regmap\"" \
    "$here/registry_live_test.cpp" "$here/../refl.cpp" "$here/../gear.cpp" "$here/../registry/ir.cpp" "$here/../registry/compose.cpp" "$here/../registry/saves.cpp" \
    "$here/../registry/formulas.cpp" "$here/../registry/regmap.cpp" "$here/../registry/report.cpp" "$here/../registry/live_table.cpp" "$here/../code_frontend.cpp" \
    -Wl,--gc-sections -o "$out/gate-writes-cost-test"
KILN_GATE_COST_N=${KILN_GATE_COST_N:-100,1000,3000} KILN_TEST_ONLY="fix-gate-writes gate_writes_cost" "$out/gate-writes-cost-test" 2>/dev/null
KILN_GATE_LOOP_N=${KILN_GATE_LOOP_N:-300,1000,3000} KILN_TEST_ONLY="gate-writes-loops gate_writes_read_loop" "$out/gate-writes-cost-test" 2>/dev/null
# fix-gamedata-gate-writes: the same over kiln.gamedata's table (GameDataEntry.Set, set_json), writes alone and a loop that reads each
# entry first (EntryAt, Get, GetJson, Set, then a Get of another field): gamedata_gate_writes_test.cpp's cost and read-loop cases.
echo '== gamedata-gate-writes-cost-test (host, -O2)'
g++ -std=c++20 -O2 -g -Wall -Wextra -Wno-unused-function -Wno-missing-field-initializers -D__fastcall= -ffunction-sections -fdata-sections \
    -I"$here/host" -I"$here/.." -I"$here/../../../core/abi" -I"$here/../../../third_party" -DKILN_REGMAP_DIR="\"$regmap\"" \
    "$here/gamedata_gate_writes_test.cpp" "$here/gamedata_api_host.cpp" "$here/../refl.cpp" "$here/../gear.cpp" "$here/../registry/ir.cpp" \
    "$here/../registry/compose.cpp" "$here/../registry/saves.cpp" "$here/../registry/formulas.cpp" "$here/../registry/regmap.cpp" \
    "$here/../registry/report.cpp" "$here/../registry/live_table.cpp" "$here/../code_frontend.cpp" \
    -Wl,--gc-sections -o "$out/gamedata-gate-writes-cost-test"
KILN_GD_COST_N=${KILN_GD_COST_N:-300,1000,3000} KILN_TEST_ONLY=gd_gate_writes_cost "$out/gamedata-gate-writes-cost-test" 2>/dev/null
KILN_GD_LOOP_N=${KILN_GD_LOOP_N:-300,1000,3000} KILN_TEST_ONLY=gd_gate_writes_read_loop "$out/gamedata-gate-writes-cost-test" 2>/dev/null
