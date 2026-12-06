#!/usr/bin/env bash
# Exercise the real queue, private copies' self-relative fields, villager brains and PreferTarget's claims on Linux with address and
# undefined-behaviour sanitizers.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=/tmp/kiln-review-rulesq}"
mkdir -p "$KILN_OUT/creatures-tests"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -fsanitize=address,undefined -I"$here/stubs" -I"$here/../../../core/abi" \
    "$here/rules_queue_test.cpp" -o "$KILN_OUT/creatures-tests/rules-queue-test"
"$KILN_OUT/creatures-tests/rules-queue-test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/stubs" \
    -I"$here/../../../core/abi" "$here/copy_relative_test.cpp" -o "$KILN_OUT/creatures-tests/copy-relative-test"
"$KILN_OUT/creatures-tests/copy-relative-test"
# villager brains (since 0.2.0-dev.31.33): the enemy brain of a villager with a combat body is off from his first step
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/stubs" \
    -I"$here/../../../core/abi" "$here/brains_test.cpp" -o "$KILN_OUT/creatures-tests/brains-test"
"$KILN_OUT/creatures-tests/brains-test"
# PreferTarget (since 0.2.0-dev.32.2): the API, timer and expiry here, every byte through kiln.world's ai.target binder (a fake)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/stubs" -I"$here/../../../core/abi" \
    "$here/prefer_test.cpp" -o "$KILN_OUT/creatures-tests/prefer-test"
"$KILN_OUT/creatures-tests/prefer-test"
# The shipped catalog knows the game's newest creatures (0.2.0-dev.32.7, Enshrouded Patch #2: the DLC pet, the new Scavengers)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/catalog_data_test.cpp" -o "$KILN_OUT/creatures-tests/catalog-data-test"
"$KILN_OUT/creatures-tests/catalog-data-test"
# creature_stats' formula values (since 0.2.0-dev.32.17): read from sigdb's addresses or refused, never a number of Kiln's
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../../../core/abi" \
    "$here/stats_values_test.cpp" -o "$KILN_OUT/creatures-tests/stats-values-test"
"$KILN_OUT/creatures-tests/stats-values-test"

# Typed NPC snapshots/replace-drop commands and synchronous calm over shifted reflected records.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$here/stubs" -I"$here/../../../core/abi" "$here/motion_test.cpp" -o "$KILN_OUT/creatures-tests/motion-test"
"$KILN_OUT/creatures-tests/motion-test"

# The replication-marks programs keep each write group in the engine's type order on the builds we have indices for
# (0.2.0-dev.32.23: DynamicAggro, engine #7/#8, got kiln_creatures_marks refused in the world).
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=all -include cstdarg \
    -I"$here/stubs" -I"$here/../../../core/abi" "$here/program_marks_test.cpp" -o "$KILN_OUT/creatures-tests/program-marks-test"
"$KILN_OUT/creatures-tests/program-marks-test"
