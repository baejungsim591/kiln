#!/usr/bin/env bash
# kiln.combat attributes: ABI layout of v2 and the attribute-resource parser, on the host (no game, no Wine).
#   native/services/combat/tests/run.sh
# Real-resource checks run when KILN_ATTR_RESOURCE names the raw bytes of keen::AttributeContainerResource, or when
# KILN_GAME_DIR (a game or server folder, read only) and KILN_SERVER_EXE (a copy of its exe) are set: the script then
# extracts the resource with tools/kfc. Without either, only the synthetic checks run.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../../.." && pwd)
: "${KILN_OUT:=/tmp/kiln-combat-tests}"
out=$KILN_OUT/combat-tests
mkdir -p "$out"
# Inline before-hit subscriptions: actual worker snapshot/mutation and native entry points over fake leaves.
python3 -I - "$here/../combat.cpp" "$out/inline_hit_globals.h" "$out/inline_hit_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index("kc::inlinehit::Callbacks g_inline_callbacks;")
b=s.index("void __fastcall hk_conclusion",a)
Path(sys.argv[2]).write_text(s[a:b])
a=s.index("uint8_t inline_class(")
b=s.index("void __fastcall hk_apply_hit",a)
c=s.index("KilnResult KILN_CALL t_hit_subscribe(")
d=s.index("const KilnCombatApi kTable = {",c)
Path(sys.argv[3]).write_text(s[a:b]+s[c:d])
PYCODE
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -D__fastcall= \
    -I"$here/../../../core/abi" -I"$out" "$here/inline_hit_test.cpp" -o "$out/inline-hit-test"
"$out/inline-hit-test"
if [[ -z ${KILN_ATTR_RESOURCE:-} && -n ${KILN_GAME_DIR:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  # AttributeContainerResource, the game's only one (listed by type; the GUID is not baked into the test)
  guid=$(cd "$out" && KILN_OUT="$out" python3 "$repo/tools/kfc/kfc.py" --game "$KILN_GAME_DIR" --exe "$KILN_SERVER_EXE" \
         list --type keen::AttributeContainerResource | head -1 | cut -d' ' -f1)
  (cd "$out" && KILN_OUT="$out" python3 "$repo/tools/kfc/kfc.py" --game "$KILN_GAME_DIR" --exe "$KILN_SERVER_EXE" \
         get "$guid" keen::AttributeContainerResource -o "$out/attributes.bin" >/dev/null)
  export KILN_ATTR_RESOURCE=$out/attributes.bin
fi
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$here/../../../plugins/emf/include" "$here/attr_test.cpp" -o "$out/attr-test"
"$out/attr-test"
# the entity pre-test of held hits (since 0.2.0-dev.27)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/hold_test.cpp" -o "$out/hold-test"
"$out/hold-test"
# the reflected layouts (since 0.2.0-dev.32.16): the transform view, damage requests' transforms, HitEventFlags bits by name
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -D__fastcall= \
    -I"$here/../../../core/abi" "$here/reflected_test.cpp" -o "$out/reflected-test"
"$out/reflected-test"
# kiln.combat.speed (Kiln's action speed, since 0.2.0-dev.31.30): rate table, routes, clock / graph / bow hooks over fakes;
# since 0.2.0-dev.32.9 the weapon classes, with the real keen::ItemRegistryResource when KILN_ITEMREG_RESOURCE names its
# bytes or the game folder is given as above (listed by type; the GUID is not baked into the test)
if [[ -z ${KILN_ITEMREG_RESOURCE:-} && -n ${KILN_GAME_DIR:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  guid=$(cd "$out" && KILN_OUT="$out" python3 "$repo/tools/kfc/kfc.py" --game "$KILN_GAME_DIR" --exe "$KILN_SERVER_EXE" \
         list --type keen::ItemRegistryResource | head -1 | cut -d' ' -f1)
  (cd "$out" && KILN_OUT="$out" python3 "$repo/tools/kfc/kfc.py" --game "$KILN_GAME_DIR" --exe "$KILN_SERVER_EXE" \
         get "$guid" keen::ItemRegistryResource -o "$out/itemregistry.bin" >/dev/null)
  export KILN_ITEMREG_RESOURCE=$out/itemregistry.bin
fi
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/speed_test.cpp" -o "$out/speed-test"
"$out/speed-test"
# the melee sampler bound to its sites (since 0.2.0-dev.31.31): hook bodies over fakes, ASan/UBSan, then TSan (threads)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/sampler_test.cpp" -o "$out/sampler-test"
"$out/sampler-test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread \
    -I"$here/../../../core/abi" "$here/sampler_test.cpp" -o "$out/sampler-test-tsan"
"$out/sampler-test-tsan"
# the sampler's per-step cost without sanitizers (-O2), as the release DLL is built
g++ -std=c++20 -O2 -Wall -Wextra -pthread -I"$here/../../../core/abi" "$here/sampler_test.cpp" -o "$out/sampler-test-o2"
"$out/sampler-test-o2" | grep -E "^sampler: (one|all)"
# kiln.combat.hostility (Kiln.PlayerHostility, since 0.2.0-dev.31.33): group tables, the snapshot, each wrapped native's decision
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" "$here/hostility_test.cpp" -o "$out/hostility-test"
"$out/hostility-test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread \
    -I"$here/../../../core/abi" "$here/hostility_test.cpp" -o "$out/hostility-test-tsan"
"$out/hostility-test-tsan"
# the villager guard (since 0.2.0-dev.31.33): hits on and by villagers with a combat body, the clamp, records, floors; ASan/UBSan, then TSan
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined "$here/guard_test.cpp" -o "$out/guard-test"
"$out/guard-test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread "$here/guard_test.cpp" -o "$out/guard-test-tsan"
"$out/guard-test-tsan"
# Ready with kiln.caps present and kiln.world unavailable must report the reason and return (the status lock held over
# the report deadlocked it: the timeout fails the run); ASan/UBSan like the other shelter tests
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -D__fastcall= -I"$here/../../npcai/tests/stubs" \
    -I"$here/../../../core/abi" "$here/../shelter.cpp" "$here/shelter_ready_test.cpp" -o "$out/shelter-ready-test"
timeout 10 "$out/shelter-ready-test"
# ... and on a build whose reflection lacks the keen::FactionType names (since 0.2.0-dev.32.16): off at Ready with the
# names in the row and the status, every hold refused
timeout 10 "$out/shelter-ready-test" no-factions
# bugs-1206: a revoked owner's holds end (the owner-retiring observer) and its later hold is refused
timeout 10 "$out/shelter-ready-test" owner-retire
timeout 10 "$out/shelter-ready-test" owner-retire-race
# combat.shelter's row follows kiln.world's ai.target binder (game update 27054986): aggro: false with the binder's reason
# while it refuses (no layout for this build, writes not ready), a changed reason re-reported, aggro: true once it applies
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -D__fastcall= -I"$here/../../npcai/tests/stubs" \
    -I"$here/../../../core/abi" "$here/../shelter.cpp" "$here/shelter_aggro_row_test.cpp" -o "$out/shelter-aggro-row-test"
timeout 10 "$out/shelter-aggro-row-test"
# the shelter (kiln.combat.shelter, 0.2.0-dev.32.1): the villager guard's civilian path for players: holds, hits on a
# sheltered player, the aggro scan's plan, the row text; ASan/UBSan, then TSan
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined "$here/shelter_test.cpp" -o "$out/shelter-test"
"$out/shelter-test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread "$here/shelter_test.cpp" -o "$out/shelter-test-tsan"
"$out/shelter-test-tsan"
# kiln.combat.damage (0.2.0-dev.32.9, kiln#174): applyDamage's four sites over a fake frame, the record the dispatcher gets,
# what it may change (eax, the crit byte) and what is never touched; ASan/UBSan
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/damage_test.cpp" -o "$out/damage-test"
"$out/damage-test"

# Read-only environment observations: real slice-wrap coordinator and owner-draining subscriptions.
sed -n '/^void KILN_CALL on_world_event(/,/^}/p' "$here/../combat.cpp" > "$out/environment_world_event.h"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$out" "$here/environment_damage_test.cpp" -o "$out/environment-damage-test"
"$out/environment-damage-test"
