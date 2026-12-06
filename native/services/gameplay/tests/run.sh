#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:?set KILN_OUT}/gameplay-host-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/component_change_test.cpp" -o "$out/component_change_test"
"$out/component_change_test"
g++ -std=c++20 -D__fastcall= -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/build_hooks_test.cpp" "$here/../demand_hooks.cpp" -o "$out/build_hooks_test"
"$out/build_hooks_test"
"$out/build_hooks_test" failure
"$out/build_hooks_test" retry
"$out/build_hooks_test" immediate
"$out/build_hooks_test" hosted
"$out/build_hooks_test" precheck
"$out/build_hooks_test" unobserved
"$out/build_hooks_test" zones
"$out/build_hooks_test" midfail
for mode in missing-body missing-false missing-done missing-done-false; do
    "$out/build_hooks_test" "$mode"
done
g++ -std=c++20 -D__fastcall= -O1 -g -pthread -ffunction-sections -fdata-sections -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$here/../../../third_party" "$here/remaining_hooks_test.cpp" "$here/../hooks.cpp" "$here/../demand_hooks.cpp" \
    "$here/../entities.cpp" "$here/../zones.cpp" "$here/../protect.cpp" -Wl,--gc-sections -o "$out/remaining_hooks_test"
for mode in r4-fallback-noworld r4-fallback-play r4-fallback-server r4-fallback-other r4-build-inject-noworld r4-late-timing r4-legacy-retry r4-legacy-retry-noworld r4-legacy-status r4-aware-status r4-build-inject-0 r4-build-inject-2 r4-build-unmarked r4-all-pace r4-all-retry r4-build-subscribe r4-build-late r4-build-immediate r4-old-host r4-native-only r4-client-menu r4-aware-host idle craft craft-threads craft-late craft-refuse craft-sigrefuse craft-tick spawn spawn-threads spawn-late spawn-refuse spawn-tick spawn-replace spawn-replace-late spawn-replace-refuse spawn-replace-sigrefuse spawn-zone spawn-zone-late spawn-update spawn-update-late \
    terraform terraform-subscribe terraform-tick terraform-threads terraform-late terraform-refuse terraform-zone terraform-zone-sphere terraform-zone-late terraform-update terraform-update-late \
    entities entities-threads entities-late entities-refuse entities-partial-refuse entities-sigrefuse entities-tick entities-filter \
    owner-retire owner-retire-off-thread; do
    "$out/remaining_hooks_test" "$mode"
done
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/craft_phase_test.cpp" -o "$out/craft_phase_test"
"$out/craft_phase_test"
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/late_fixture_test.cpp" -o "$out/late_fixture_test"
"$out/late_fixture_test"
# kiln.gameplay.protect (since 0.2.0-dev.31.33): kinds, the object table, the input actions' consume write, slot numbers
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/protect_test.cpp" -o "$out/protect_test"
"$out/protect_test"
# event:Gameplay's fields: every cancelable event kind's field (gate_fields.h; review of INT3a: 31.33's protection kinds)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/gate_fields_test.cpp" -o "$out/gate_fields_test"
"$out/gate_fields_test"
# kiln.gameplay.hammer (since 0.2.0-dev.32.16): the per-player table, refusals, the lazy install, the link's lookup;
# ASan/UBSan, then TSan for the link's lock-free reads
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$here/.." "$here/hammer_test.cpp" "$here/../hammer_core.cpp" -o "$out/hammer_test"
"$out/hammer_test"
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -Werror -fsanitize=thread \
    -I"$here/../../../core/abi" -I"$here/.." "$here/hammer_test.cpp" "$here/../hammer_core.cpp" -o "$out/hammer_test-tsan"
"$out/hammer_test-tsan"
# zones' overlaps (since 0.2.0-dev.32.16): KILN_GAMEPLAY_ZONE_SMALLEST_WINS through zones.cpp's own table and check
g++ -std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/zone_rank_test.cpp" -o "$out/zone_rank_test"
"$out/zone_rank_test"
# kiln.gameplay.protect's held client actions (since 0.2.0-dev.32.18): this service's Pre, kiln.playerstate's hold point
# and Kiln.Players' reader end to end on a made-up world; then a build whose sigdb and kiln.types disagree on one input
g++ -std=c++20 -D__fastcall= -O1 -g -pthread -ffunction-sections -fdata-sections -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$here/../../../third_party" "$here/held_test.cpp" "$here/../hooks.cpp" "$here/../demand_hooks.cpp" \
    "$here/../entities.cpp" "$here/../zones.cpp" "$here/../protect.cpp" "$here/../intercept.cpp" -Wl,--gc-sections -o "$out/held_test"
"$out/held_test"
"$out/held_test" mismatch
