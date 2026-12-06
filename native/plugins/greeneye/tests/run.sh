#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Linux host tests of Greeneye's actual signature lookup and of kiln_greeneye_bridge's logic. No Wine or game.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../../build}/greeneye-tests
mkdir -p "$out"
"${CXX:-c++}" -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/host" -I"$here/../include" "$here/find_code_test.cpp" -o "$out/find_code_test"
# kiln_greeneye_bridge's logic (src/bridge.h, 0.2.0-dev.32.17): the token table, the answers and refusals, each generation's
# own owner and its retirement (bugs-1206); again under ThreadSanitizer (mods ask from their own threads while a reload adds
# generations and retires them)
"${CXX:-c++}" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/bridge_test.cpp" -o "$out/bridge_test"
"${CXX:-c++}" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread \
    -I"$here/../../../core/abi" "$here/bridge_test.cpp" -o "$out/bridge_tsan_test"
# greeneye-run-idle (since 0.2.0-dev.32.24): a hot reload in the main menu revokes the old generation's owner at that UI
# frame (src/bridge.h IdleRevokes, KilnApi.run_idle), checked against kiln.ui's real after_frame (services/ui/game.cpp)
ui=$here/../../../services/ui
"${CXX:-c++}" -std=c++20 -O1 -g -Wall -Wextra -pthread -ffunction-sections -fdata-sections -fsanitize=address,undefined \
    -iquote "$ui" -I"$ui/tests/game_host" -I"$ui/tests/stubs" -I"$here/../../../core/abi" -I"$here/../src" \
    "$here/menu_revoke_test.cpp" -Wl,--gc-sections -o "$out/menu_revoke_test"
# a Greeneye mod's map layer through the bridge (kiln.map v4, kiln#184): made under its generation's owner, gone with
# that owner at a hot reload's revoke, the next generation's own layer drawn (kiln.map's real layer table, a fake core)
"${CXX:-c++}" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$here/../../../core/src/services" "$here/map_layers_bridge_test.cpp" \
    -o "$out/map_layers_bridge_test"
failed=0
"$out/bridge_test" || failed=1
"$out/bridge_tsan_test" || failed=1
"$out/menu_revoke_test" || failed=1
"$out/map_layers_bridge_test" || failed=1
for scenario in plain short-hook r11-hook rel32-hook indirect-hook indirect-slot unreadable-slot inside-image-slot inside-pattern mixed-patches duplicate unreadable mismatch truncated fallback-hook changed-file live-patch read-fault allocation-failure zero-tail raw-tail relocations read-plain read-hooked read-later read-first read-dense read-notes kiln-view kiln-view-none; do
    "$out/find_code_test" "$scenario" || failed=1
done
exit "$failed"
