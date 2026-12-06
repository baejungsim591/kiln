#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.items host tests under plain Wine, no game: the item-instance stamps and reads (instances_test.cpp), the gear
# options (pide_test.cpp), the equip logic (equip_test.cpp), the forge actions' logic (gems_test.cpp), the station actions' logic (stations_test.cpp), the ingredient rows' count hook (stock_ui_native_test.cpp), the gear writes' logic (gear_test.cpp), the container renames' text check and steps against a fake string table (rename_test.cpp), the equipment-set snapshot, store, planner, executor and request order (setsnap_test.cpp, setplan_test.cpp, setexec_test.cpp, setorder_test.cpp) and the moves, ledger, transfer
# rules, handlers, reports and hook chaining against a fake inventory world (move_test.cpp). What they prove is the
# service's own logic; the game's behaviour is the lab test mods/tests/items-test.
#   KILN_OUT=<build dir> native/services/items/tests/run.sh
# Exit code 0 = every check passed. The hook chain runs in two more processes (hooks are never removed).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
export KILN_OUT=${KILN_OUT:-$here/../../../build}
"$here/../../../build.sh" items-move-test items-pide-test items-results-test items-instances-test items-equip-test items-setsnap-test items-setplan-test items-setexec-test items-layout-test items-setorder-test items-wear-test items-toolwear-test items-toolwear-table-test items-gems-test items-stations-test items-gear-test items-rename-test items-craft-sources-test items-craft-payment-test items-lock-sources-test items-respec-sources-test items-build-sources-test items-item-fill-test items-craft-preview-test items-stock-ui-test items-dye-sources-test items-dyes-native-test items-storage-native-test items-client-stations-native-test >/dev/null
bin=$KILN_OUT/cmake/bin/items-tests
export WINEPREFIX=$KILN_OUT/items-tests-pfx WINEDEBUG=-all WINEDLLOVERRIDES="mscoree=;mshtml=;winedbg.exe=d"
# no window may reach the desktop: an unset WAYLAND_DISPLAY means the desktop's wayland-0
unset DISPLAY; export WAYLAND_DISPLAY=kiln-no-display
mkdir -p "$WINEPREFIX"
[[ -f $WINEPREFIX/system.reg ]] || wine wineboot -i >/dev/null 2>&1
fail=0
for run in "items-client-stations-native-test.exe" "items-storage-native-test.exe" "items-move-test.exe storage" "items-rename-test.exe" "items-gear-test.exe" "items-stations-test.exe" "items-craft-sources-test.exe" "items-craft-payment-test.exe" "items-lock-sources-test.exe" "items-respec-sources-test.exe" "items-build-sources-test.exe" "items-item-fill-test.exe" "items-craft-preview-test.exe" "items-stock-ui-test.exe" "items-dye-sources-test.exe" "items-dyes-native-test.exe" "items-gems-test.exe" "items-wear-test.exe" "items-toolwear-test.exe" "items-toolwear-table-test.exe" "items-results-test.exe" "items-equip-test.exe" "items-setsnap-test.exe" "items-setplan-test.exe" "items-setexec-test.exe" "items-layout-test.exe" "items-setorder-test.exe" "items-instances-test.exe" "items-pide-test.exe" "items-move-test.exe" "items-move-test.exe chain-before" "items-move-test.exe chain-after" "items-move-test.exe partial-install" "items-move-test.exe links" "items-move-test.exe review" "items-move-test.exe move-off" "items-move-test.exe stamps" "items-move-test.exe replace" "items-move-test.exe checked-take" "items-move-test.exe take-unchanged" "items-move-test.exe give-equip" "items-move-test.exe received"; do
  echo "== $run"
  # shellcheck disable=SC2086
  wine "$bin/"$run || fail=1
done
# the transfer hooks' world check and the sort's kept slots (xfer_logic.h, EMBER #1) on the host (no Wine, no game)
echo "== xfer_logic_test (host)"
bash "$here/xfer_logic_test.sh" || fail=1
# kiln.items.received's pure part (received_logic.h, 0.2.0-dev.32.11; the replaced item since 0.2.0-dev.32.11): which items
# of a committed transaction players received, from where, and what a declared replacement took the place of, on fake
# transactions (no Wine, no game)
echo "== received_test (host)"
bash "$here/received_logic_test.sh" || fail=1
# the items received / move like a pickup sigdb rows on read-only exe copies (never run); every copy given is checked
echo "== received_sigdb_test.py"
if [[ -n ${KILN_SERVER_EXE:-} || -n ${KILN_CLIENT_EXE:-} ]]; then
  python3 -I "$here/received_sigdb_test.py" ${KILN_SERVER_EXE:+--exe "$KILN_SERVER_EXE"} ${KILN_SERVER_NEW_EXE:+--exe "$KILN_SERVER_NEW_EXE"} \
    ${KILN_CLIENT_EXE:+--exe "$KILN_CLIENT_EXE"} || fail=1
else
  echo "SKIP items received signatures: supply KILN_SERVER_EXE and/or KILN_CLIENT_EXE static copies"
fi
# kiln.items.inventory_kinds' pure part (inventory_kinds_logic.h, GitHub issue #138) on the host (no Wine, no game)
echo "== inventory_kinds_test (host)"
g++ -std=c++20 -Wall -Wextra -I"$here/../../../core/abi" "$here/inventory_kinds_test.cpp" -o "$KILN_OUT/inventory_kinds_test" &&
  "$KILN_OUT/inventory_kinds_test" || fail=1
# moves within one owner's pure part (slotmove_logic.h, KILN_ITEMS_MOVE_WITHIN, 0.2.0-dev.32.11) on the host (no Wine, no
# game); the engine's side is items-move-test.exe's "within" cases (in its full run above, and its mode "within")
echo "== slotmove_logic_test (host)"
bash "$here/slotmove_logic_test.sh" || fail=1
# where keen::ItemInfo keeps itemLevelRange per build (item_info.h, server 27054986) from a fake kiln.types
echo "== item_info_test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/item_info_test.cpp" \
  -o "$KILN_OUT/item_info_test" && "$KILN_OUT/item_info_test" || fail=1
# Production armour layout guard against per-build ItemInfo reflection (no Wine, no game).
echo "== scale_runtime_test (host)"
bash "$here/scale_runtime_test.sh" || fail=1
# kiln.item_costs' pure part (costs_logic.h, 0.2.0-dev.32) on the host (no Wine, no game)
echo "== costs_test (host)"
g++ -std=c++20 -Wall -Wextra -I"$here/../../../core/abi" "$here/costs_test.cpp" -o "$KILN_OUT/costs_test" &&
  "$KILN_OUT/costs_test" || fail=1
# the durability refresh after a live balance change (durability_refresh.h, kiln.internal.items; live-balance 4c) on the host
# (no Wine, no game): a fake world find and gear queue, gear_logic.h's real plan
echo "== durability_refresh_test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$here/../../../core/abi" \
  "$here/durability_refresh_test.cpp" -o "$KILN_OUT/durability_refresh_test" && "$KILN_OUT/durability_refresh_test" || fail=1
# Production queue and sweep lifecycle with host fakes (no Wine, no game).
echo "== durability_refresh_runtime_test (host)"
bash "$here/durability_refresh_runtime_test.sh" || fail=1
# the builds whose record qualifies kiln.toolwear's debit against the program catalog (no Wine, no game)
echo "== wear_catalog_test.py"
python3 -I "$here/wear_catalog_test.py" || fail=1
# the player storage sigdb rows on read-only exe copies (KILN_SERVER_EXE / KILN_CLIENT_EXE, read as files, never run);
# a side without a copy of the qualified build is skipped with a message
echo "== storage_sigdb_test.py"
python3 -I "$here/storage_sigdb_test.py" || fail=1
# kiln.stations.client's pure part (client_stations_logic.h, 0.2.0-dev.31.13) on the host (no Wine, no game)
echo "== client_stations_test (host)"
g++ -std=c++20 -Wall -Wextra -I"$here/../../../core/abi" "$here/client_stations_test.cpp" -o "$KILN_OUT/client_stations_test" &&
  "$KILN_OUT/client_stations_test" || fail=1
# the live crafting-stock overlay's pure part and its pass on a fake bases system (basestock_logic.h, kiln.internal.basestock;
# 0.2.0-dev.32.3) on the host (no Wine, no game)
echo "== basestock_test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$here/../../../core/abi" \
  "$here/basestock_test.cpp" -o "$KILN_OUT/basestock_test" && "$KILN_OUT/basestock_test" || fail=1
echo "== basestock_runtime_test (host)"
bash "$here/basestock_runtime_test.sh" || fail=1
echo "== basestock_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/basestock_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP crafting stock overlay signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
# the code kiln.items checks before its dye and gear-option hooks: the sites' sigdb patterns and end symbols
# (0.2.0-dev.32.16), on read-only exe copies (never run); every copy given is checked
echo "== checked_code_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} || -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/checked_code_sigdb_test.py" ${KILN_CLIENT_EXE:+--exe "$KILN_CLIENT_EXE"} ${KILN_SERVER_EXE:+--exe "$KILN_SERVER_EXE"} \
    ${KILN_SERVER_NEW_EXE:+--exe "$KILN_SERVER_NEW_EXE"} || fail=1
else
  python3 -I "$here/checked_code_sigdb_test.py" || fail=1  # the source and definition checks alone
fi
echo "== client_stations_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/client_stations_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP client station view signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== craft_preview_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/craft_preview_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP craft preview signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== build_sources_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  # GitHub #189: KILN_CLIENT_NEW_EXE / KILN_SERVER_NEW_EXE add a client or server of the 12-01 game update on (their two
  # building layouts captured: the cursor query's material +0x78, the build menu's 0xa20-byte groups)
  python3 -I "$here/build_sources_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" \
    ${KILN_CLIENT_NEW_EXE:+--client-new "$KILN_CLIENT_NEW_EXE"} ${KILN_SERVER_NEW_EXE:+--server-new "$KILN_SERVER_NEW_EXE"} || fail=1
else
  echo "SKIP build sources signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== lock_sources_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/lock_sources_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP lock sources signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== gems_sigdb_test.py"
# the forge's gem handler per build (gems.craft, gems.payers); KILN_SERVER_NEW_EXE adds server 27054986 (d6037fd6) and
# KILN_SERVER_NEW_CATALOG its program catalog (tools/typegen/catalog.py dump) when sigdb/programs has none
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/gems_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" \
    ${KILN_SERVER_NEW_EXE:+--server-new "$KILN_SERVER_NEW_EXE"} ${KILN_SERVER_NEW_CATALOG:+--catalog "$KILN_SERVER_NEW_CATALOG"} || fail=1
else
  echo "SKIP gem handler signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== respec_sources_sigdb_test.py"
# KILN_CLIENT_NEW_EXE adds a newer client's Rune row (27054636, 27063612 or 27093864; 0.2.0-dev.32.14)
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/respec_sources_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" \
    ${KILN_CLIENT_NEW_EXE:+--client-new "$KILN_CLIENT_NEW_EXE"} || fail=1
else
  echo "SKIP respec sources signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== respec_price_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} || -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/respec_price_sigdb_test.py" ${KILN_CLIENT_EXE:+--client "$KILN_CLIENT_EXE"} \
    ${KILN_SERVER_EXE:+--server "$KILN_SERVER_EXE"} ${KILN_SERVER_NEW_EXE:+--server "$KILN_SERVER_NEW_EXE"} || fail=1
else
  echo "SKIP respec/FreeSkills signature: supply KILN_CLIENT_EXE and/or KILN_SERVER_EXE static copies"
fi
echo "== item_fill_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/item_fill_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP item fill signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== sort_keep_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/sort_keep_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP sort keep signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
echo "== give_equip_instance_ammo_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/give_equip_instance_ammo_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP GiveEquip instance-backed ammo signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
exit $fail
