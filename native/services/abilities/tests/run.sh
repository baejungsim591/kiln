#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host tests of kiln.abilities' native thunk decisions and the program verifier, with ASan/UBSan:
#   KILN_OUT=<build dir> native/services/abilities/tests/run.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:?set KILN_OUT}/abilities-host-test
mkdir -p "$out"
flags=(-std=c++20 -O1 -g -pthread -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined
       -D__fastcall= -I"$here/.." -I"$here/../../../core/abi" -I"$here/../../../third_party")
g++ "${flags[@]}" "$here/natives_test.cpp" "$here/../verify.cpp" -o "$out/natives_test"
"$out/natives_test"

# TriggerSequence's "no input" (PlayerInputType.Count) per build from a fake kiln.types of 26430253 and 27054986
g++ "${flags[@]}" -I"$here/../../rules/tests/stubs" "$here/input_none_test.cpp" -o "$out/input_none_test"
"$out/input_none_test"

# item_use (since 0.2.0-dev.30.3): item_use.h's layout and verdicts against a fake kiln.types, and abilities.cpp's own
# t_item_use against a fake kiln.items, fake Actor / ActorInput components and a fake TriggerSequence.
python3 - "$here/../abilities.cpp" "$out/item_use_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
start = s.index("kab::use::Layout g_use;")
end = s.index("// ---- item-aware buff request:", start)
Path(sys.argv[2]).write_text(s[start:end])
PYCODE
g++ "${flags[@]}" -I"$out" "$here/item_use_test.cpp" -o "$out/item_use_test"
"$out/item_use_test"

python3 -I - "$here/../abilities.cpp" "$out/buff_item_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
start = s.index("// ---- item-aware buff request:")
end = s.index("const KilnAbilitiesApi kTable = {", start)
Path(sys.argv[2]).write_text(s[start:end])
PYCODE
g++ "${flags[@]}" -I"$out" "$here/buff_item_test.cpp" "$here/../verify.cpp" -o "$out/buff_item_test"
"$out/buff_item_test"

# The impact pool watch's pure parts (impact_watch.h): layout check, thresholds, top programs, age table, control words;
# since 0.2.0-dev.31.33 fates, the creation ring, makers, the maker table, orphan counts, suspects and the cleanup's pick.
g++ "${flags[@]}" "$here/impact_watch_test.cpp" -o "$out/impact_watch_test"
"$out/impact_watch_test"
# The watch's headers stand alone (review of kiln#116: impact_watch.h used std::memcmp/memcpy without <cstring>).
for h in impact_watch.h impact_settings.h; do echo "#include \"$h\"" | g++ "${flags[@]}" -fsyntax-only -x c++ -; done
# kiln.json "impacts" (impact_settings.h, since 0.2.0-dev.31.33): the stamina LifeTime and the orphan cleanup switches.
g++ "${flags[@]}" "$here/impact_settings_test.cpp" -o "$out/impact_settings_test"
"$out/impact_settings_test"

# Compile the actual Windows thunk body against a tiny fake dispatcher on the host.
python3 - "$here/../abilities.cpp" "$out/thunk_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
source = Path(sys.argv[1]).read_text()
start = source.index("template <int I>\nNativeResult* __fastcall thunk")
end = source.index("\ntemplate <int... I>", start)
Path(sys.argv[2]).write_text(source[start:end])
PYCODE
g++ "${flags[@]}" -I"$out" "$here/thunk_test.cpp" -o "$out/thunk_test"
"$out/thunk_test"

python3 - "$here/../abilities.cpp" "$out/registration_under_test.h" "$out/slot_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
source = Path(sys.argv[1]).read_text()
start = source.index("int add_kiln_native(")
end = source.index("\nKilnResult KILN_CALL t_native_register(", start)
registration = source[start:end]
start = source.index("void free_retired()")
end = source.index("\n// The program `id`", start)
registration += "\n" + source[start:end]
start = source.index("void dispatch_managed(")
end = source.index("\nstd::atomic<uint32_t> g_slow_logged", start)
registration += "\n" + source[start:end]
start = source.index("void check_programs_ready()")
end = source.index("\nvoid expire()", start)
registration += "\n" + source[start:end]
start = source.index("KilnResult KILN_CALL t_native_state(")
end = source.index("\nKilnResult KILN_CALL t_native_attach_state(", start)
Path(sys.argv[2]).write_text(registration + "\n" + source[start:end])
start = source.index("enum SlotKind")
end = source.index("\nstd::unordered_map<uint32_t, int> g_slot_of", start)
Path(sys.argv[3]).write_text(source[start:end])
# bugs-1206: register_sync, take_off, release_owner and the owner-retiring observer
start = source.index("KilnResult KILN_CALL t_native_register_sync(")
retire = source[start:source.index("\nKilnResult KILN_CALL t_native_unregister(", start)]
start = source.index("KilnResult release_owner(KilnOwner owner, int64_t wait_ns)")
retire += "\n" + source[start:source.index("// since 0.2.0-dev.29 (see the table)\nKilnResult KILN_CALL t_native_attach(", start)]
Path(sys.argv[2]).with_name("retire_under_test.h").write_text(retire)
PYCODE
g++ "${flags[@]}" -I"$out" "$here/registration_test.cpp" -o "$out/registration_test"
"$out/registration_test"

python3 - "$here/../abilities.cpp" "$out/watchdog_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index("void watchdog_loop()"):s.index("void start_watchdog()")])
PYCODE
g++ "${flags[@]}" -I"$out" "$here/watchdog_test.cpp" -o "$out/watchdog_test"
"$out/watchdog_test"

python3 - "$here/../abilities.cpp" "$out/ecs_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
start = s.index("bool world_foreign()")
prefix = s[start:s.index("\n}\n", start) + 3]
Path(sys.argv[2]).write_text(prefix + s[s.index("const EcsView* ecs_for("):s.index("// ---- the watchdog")])
PYCODE
g++ "${flags[@]}" -I"$out" "$here/ecs_test.cpp" -o "$out/ecs_test"
"$out/ecs_test"

# Exercise the production queue, drained stop and next-Pre delivery/cancellation bodies.
python3 - "$here/../abilities.cpp" "$out/events_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
queue = s[s.index("bool push_event("):s.index("KilnAbilityEvent new_event(")]
delivery = s[s.index("    // collect events\n"):s.index("\nvoid KILN_CALL on_world(")]
stop = s[s.index("void KILN_CALL on_world("):s.index("// ------------------------------------------------------------------------------------------- table")]
Path(sys.argv[2]).write_text(queue + "\nvoid deliver(uintptr_t world) {\n" + delivery + stop)
PYCODE
g++ "${flags[@]}" -I"$out" "$here/events_test.cpp" -o "$out/events_test"
"$out/events_test"

# #108: the program lifecycle across world changes (add_program, refresh_programs, check_programs_ready, on_world)
# against a fake ImpactRegistry: the same registry address again, another one, a stop that is never seen. Twice: with
# ASan/UBSan, and with TSan for the stop on the destroying thread against the tick thread's registrations.
python3 - "$here/../abilities.cpp" "$out/programs_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
programs = s[s.index("// ---- programs ----"):s.index("// ------------------------------------------------------------------------------------------- Pre")]
ready = s[s.index("void check_programs_ready()"):s.index("\nvoid expire()")]
stop = s[s.index("void KILN_CALL on_world("):s.index("// ------------------------------------------------------------------------------------------- table")]
Path(sys.argv[2]).write_text(programs + "\n" + ready + "\n" + stop)
PYCODE
g++ "${flags[@]}" -I"$out" "$here/programs_test.cpp" "$here/../verify.cpp" -o "$out/programs_test"
"$out/programs_test"
tsan=("${flags[@]/-fsanitize=address,undefined/-fsanitize=thread}")
g++ "${tsan[@]}" -I"$out" "$here/programs_test.cpp" "$here/../verify.cpp" -o "$out/programs_test_tsan"
TSAN_OPTIONS=halt_on_error=1 "$out/programs_test_tsan"
