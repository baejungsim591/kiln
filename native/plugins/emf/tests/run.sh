#!/usr/bin/env bash
# Host tests of kiln-emf's EmfApi v10 wheel, v18 attributes, v22-v26 logic, v28-v49 answers, v28 on_player, v29 item names, v31 on_hit, v32 buffs, v33 markers, v35 player_view and v39/v40 orders (src/v26_model.*, api_*.cpp
# against fake Kiln services): no game, no Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/emf-host-test
mkdir -p "$out"
python3 -I "$here/hosting_test.py" "$here/../src" "$out"
# G5b: EMF mods' in-place component writes attributed by diff (src/diff_attr.h) over a fake world
KILN_OUT=$KILN_OUT "$here/diff_attr_test.sh"
# review of G5b: a package switched off runs under a plain owner kiln.gate does not count as there (src/package_owner.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../src" -I"$here/../include" -I"$here/../../../core/abi" \
    "$here/package_owner_test.cpp" -o "$out/package_owner_test"
"$out/package_owner_test"
g++ -std=c++20 -Wall -Wextra -I"$here/../include" "$here/abi_test.cpp" -o "$out/abi_test"
g++ -std=c++20 -Wall -Wextra -I"$here/../src" "$here/compat_ticks_test.cpp" -o "$out/compat_ticks_test"
"$out/compat_ticks_test"
"$out/abi_test"
g++ -std=c++20 -Wall -Wextra -I"$here/../src" "$here/bundled_lua_test.cpp" -o "$out/bundled_lua_test"
# a profile entry's switch over mod.json's "enabled": false (src/mod_switch.h; Beastmaster, Nexus 412)
g++ -std=c++20 -Wall -Wextra -I"$here/../src" "$here/mod_switch_test.cpp" -o "$out/mod_switch_test"
"$out/mod_switch_test"
python3 -I "$here/mod_switch_settings_test.py" "$here/../src" "$out"
# world_setting_set's value check (Kiln 0.2.0-dev.32: no range for mods, only what kiln.settings can take)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../src" -I"$here/../../../core/abi" "$here/ws_value_test.cpp" -o "$out/ws_value_test"
"$out/ws_value_test"
"$out/bundled_lua_test"
g++ -std=c++20 -Wall -Wextra -I"$here/host" -I"$here/../include" "$here/client_probe_test.cpp" -o "$out/client_probe_test"
"$out/client_probe_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../include" -I"$here/../src" \
    "$here/v26_model_test.cpp" "$here/../src/v26_model.cpp" -o "$out/v26_model_test"
"$out/v26_model_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/glue_test.cpp" "$here/../src/api_windows.cpp" "$here/../src/api_wheel.cpp" "$here/../src/api_attributes.cpp" "$here/../src/api_level.cpp" "$here/../src/api_components.cpp" "$here/../src/api_events.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_paths.cpp" "$here/../src/api_villagers.cpp" "$here/../src/villager_model.cpp" "$here/../src/api_terrain.cpp" "$here/../src/v26_model.cpp" \
    -o "$out/glue_test"
"$out/glue_test" "$out"
"$out/glue_test" "$out" no-render
# Chat speaker identity, SYSTEM flags and queued delivery through the production api_game.cpp.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -ffunction-sections -fdata-sections \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/chat_test.cpp" "$here/../src/v26_model.cpp" -Wl,--gc-sections -o "$out/chat_test"
"$out/chat_test"
# v36 checked building pickup/refunds through native build/items/content and rarity-aware pickups.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -ffunction-sections -fdata-sections \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/remove_building_test.cpp" -Wl,--gc-sections -o "$out/remove_building_test"
"$out/remove_building_test"
# v30 custom character names through the appended kiln.players read.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/character_name_test.cpp" "$here/../src/api_v40.cpp" -o "$out/character_name_test"
"$out/character_name_test"
# v38 directional doors through the appended native service.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/doors_test.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_doors.cpp" -o "$out/doors_test"
"$out/doors_test"
# v43 permissions through kiln.players: the production adapter, no game reads.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/permissions_test.cpp" "$here/../src/api_v40.cpp" -o "$out/permissions_test"
"$out/permissions_test"
# v37/v48/v49 paths: production adapter, absent service and a fake native pull queue.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/path_test.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_paths.cpp" -o "$out/path_test"
"$out/path_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/path_walk_test.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_paths.cpp" -o "$out/path_walk_test"
"$out/path_walk_test"
# v39 enemy orders and v40 move orders on kiln.creature_control leases, kiln.creatures and kiln.spawn (0.2.0-dev.31.13;
# also built natively: emf-orders-test).
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/orders_test.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_orders.cpp" "$here/../src/orders_model.cpp" \
    "$here/../src/api_hit_rules.cpp" "$here/../src/hit_rules_model.cpp" \
    -o "$out/orders_test"
"$out/orders_test"
"$out/orders_test" renumbered  # the same game on a build that renumbered enemy01::State and FactionType
# v44/v45/v47 terrain translation, async queue and callback timing.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/terrain_test.cpp" "$here/../src/api_terrain.cpp" -o "$out/terrain_test"
"$out/terrain_test"
# v34 ground_at (kiln#142 G1): EMF's ground search on kiln.queries rays/water and kiln.build loading, the model and the
# production adapter on fake services.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/ground_test.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_ground.cpp" "$here/../src/ground_model.cpp" -o "$out/ground_test"
"$out/ground_test"
# v34 cursor/clicks and v35 fog/game-map snapshots on native map services.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/map_test.cpp" "$here/../src/api_map.cpp" -o "$out/map_test"
"$out/map_test"
# Native map-action registration and callback translation, with the owning registry model.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    -I"$here/../../../core/src/services" "$here/actions_test.cpp" "$here/../src/api_v40.cpp" "$here/../src/api_actions.cpp" -o "$out/actions_test"
"$out/actions_test"
# v33 markers and v47 bars on kiln.markers (0.2.0-dev.31.13): the production adapter with a fake kiln.markers.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/markers_test.cpp" "$here/../src/api_markers.cpp" -o "$out/markers_test"
"$out/markers_test"
"$out/markers_test" no-service
# Spawn-time yaw and component forwarding use the production adapter (no game).
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/spawn_test.cpp" "$here/../src/api_spawn.cpp" -o "$out/spawn_test"
"$out/spawn_test"
# v31 on_hit through the production event relay (0.2.0-dev.30.3)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/hits_test.cpp" "$here/../src/api_hits.cpp" "$here/../src/hits_model.cpp" "$here/../src/api_events.cpp" \
    "$here/../src/api_hit_rules.cpp" "$here/../src/hit_rules_model.cpp" "$here/../src/api_environment_hits.cpp" -o "$out/hits_test"
for mode in "" before environment no-mods no-relay mod-event bad-layout bad-size item-layout; do "$out/hits_test" $mode; done
# v28 on_player through the production event relay, v29 item_name and game_language (0.2.0-dev.32.17; also built
# natively: emf-players-test, emf-text-test)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/players_test.cpp" "$here/../src/api_players.cpp" "$here/../src/players_model.cpp" "$here/../src/api_events.cpp" \
    -o "$out/players_test"
for mode in "" host unavailable goes-off no-types no-mods; do "$out/players_test" $mode; done
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/text_test.cpp" "$here/../src/api_text.cpp" -o "$out/text_test"
"$out/text_test"
# v32 buffs and v35 player_view (0.2.0-dev.31.13): the production adapters with fake services; the two Impact programs
# through kiln.abilities' own verifier
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -D__fastcall= \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    -I"$here/../../../services/abilities" \
    "$here/buffs_test.cpp" "$here/../src/buffs_model.cpp" "$here/../src/api_buffs.cpp" "$here/../src/api_view.cpp" \
    "$here/../src/api_v40.cpp" "$here/../src/api_terrain.cpp" "$here/../../../services/abilities/verify.cpp" -o "$out/buffs_test"
for mode in "" client server; do "$out/buffs_test" $mode; done
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -DKEMF_NET_CLIENT_TEST \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/net_test.cpp" "$here/../src/api_net.cpp" "$here/../src/api_net_client.cpp" \
    "$here/../src/net/net_service.cpp" "$here/../src/net/net_link.cpp" "$here/../src/net/net_line.cpp" "$here/../src/net/net_peers.cpp" \
    -o "$out/net_test"
"$out/net_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -DKEMF_PORTRAIT_TEST \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" -I"$here/../../../third_party" \
    "$here/portraits_test.cpp" "$here/../src/api_portraits.cpp" "$here/../src/v26_model.cpp" -o "$out/portraits_test"
"$out/portraits_test" "$out"
# kiln-emf's disk thread and the slow-Pre line (0.2.0-dev.29.17); argv[1]: the sources the no-disk-on-tick check reads
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread -I"$here/../src" \
    "$here/io_worker_test.cpp" -o "$out/io_worker_test"
"$out/io_worker_test" "$here/../src"
# for_each_entity's entity-map read and the per-mod cost line (0.2.0-dev.30.7); the benchmark at -O2 without sanitizers
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../src" \
    "$here/entity_scan_test.cpp" -o "$out/entity_scan_test"
"$out/entity_scan_test"
g++ -std=c++20 -O2 -Wall -Wextra -I"$here/../src" "$here/entity_scan_test.cpp" -o "$out/entity_scan_bench"
"$out/entity_scan_bench" bench
"$out/entity_scan_bench" bench fresh
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/mod_cost_test.cpp" -o "$out/mod_cost_test"
"$out/mod_cost_test"

# v46 typed villager movement and HOLD rules, production adapter/model.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/host" -I"$here/../include" -I"$here/../src" -I"$here/../../../core/abi" -I"$here/../../../services/players" \
    "$here/villagers_test.cpp" "$here/../src/api_villagers.cpp" "$here/../src/villager_model.cpp" -o "$out/villagers_test"
"$out/villagers_test"
