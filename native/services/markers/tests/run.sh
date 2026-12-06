#!/usr/bin/env bash
# kiln.markers' host tests: no game, no Wine. The v1 ABI (sizes and offsets; the header compiles as C11 and C++), the store, the icon catalog,
# wire v1, the link, the personal-pin contract and optional static pin signatures (KILN_CLIENT_EXE / KILN_SERVER_EXE).
#   KILN_OUT=<build dir> native/services/markers/tests/run.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
abi=$here/../../../core/abi
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/markers-host-test
mkdir -p "$out"

# The header is C: it compiles as C11 (its own size asserts included).
printf '#include "services/kiln_markers.h"\n_Static_assert(KILN_MARKER_WORLD == 4, "surfaces");\n' |
  gcc -std=c11 -Wall -Wextra -pedantic -fsyntax-only -I"$abi" -x c -
echo "PASS kiln_markers.h compiles as C11"
printf '#include "services/kiln_pins.h"\n_Static_assert(sizeof(KilnPinsApi) == 56, "pins table");\n' |
  gcc -std=c11 -Wall -Wextra -pedantic -fsyntax-only -I"$abi" -x c -
echo "PASS kiln_pins.h compiles as C11"
g++ -std=c++20 -O1 -g -Wall -Wextra -I"$abi" "$here/pins_abi_test.cpp" -o "$out/pins_abi_test"
"$out/pins_abi_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -DKILN_PINS_TEST -I"$here/.." -I"$abi" "$here/pins_watch_test.cpp" "$here/../pins_watch.cpp" "$here/../pins_write.cpp" "$here/../text.cpp" "$here/../guard.cpp" -o "$out/pins_watch_test"
"$out/pins_watch_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -DKILN_PINS_TEST -I"$here/.." -I"$abi" -I"$here/../../../third_party" "$here/pins_write_test.cpp" "$here/../pins_watch.cpp" "$here/../pins_write.cpp" \
  "$here/../pins_gate.cpp" "$here/../text.cpp" "$here/../guard.cpp" -o "$out/pins_write_test"
"$out/pins_write_test"
printf '#include "services/kiln_markers_lab.h"\n_Static_assert(sizeof(KilnMarkersLabApi) == 32, "lab table");\n' |
  gcc -std=c11 -Wall -Wextra -pedantic -fsyntax-only -I"$abi" -x c -
echo "PASS kiln_markers_lab.h compiles as C11"

g++ -std=c++20 -O1 -g -Wall -Wextra -I"$abi" "$here/abi_test.cpp" -o "$out/abi_test"
"$out/abi_test"

# The logical store with a fake world clock (M01, M02, M14 logical half), its publishers, limits, error rule, world stop
# and subscriptions; four writer threads against a dispatching one.
src=$here/..
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/store_test.cpp" "$src/store.cpp" "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" "$src/guard.cpp" -o "$out/store_test"

g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/appearance_test.cpp" "$src/store.cpp" "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" "$src/guard.cpp" -o "$out/appearance_test"
"$out/appearance_test"
"$out/store_test"


# The icon catalog on synthetic resources (M13 client half): readers and bounds, keys and aliases, the digest, resolve,
# warm-up, the fast-travel refusal, the build pair's question. (tests/catalog_offline.cpp reads a client's dumped resources; it is
# not run here: it needs the game's files.)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/catalog_test.cpp" "$src/catalog.cpp" "$src/store.cpp" "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" "$src/guard.cpp" \
  -o "$out/catalog_test"
"$out/catalog_test"

# Admission, visibility and the native map list on fakes (M03 with a sentinel list, M04, M14 visibility half, the reason
# precedence, the entry encoder, the heading; issue 159: the list in a frame, the game's clear and refill at every client
# SimStep, Kiln's Post at the ticked ones, the kept rows written again at each step's end, the UI frame's read).
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/surfaces_test.cpp" "$src/select.cpp" "$src/visibility.cpp" "$src/map_list.cpp" -o "$out/surfaces_test"
"$out/surfaces_test"

# The world draw decision on a fake render table (v4 styles, v3 fallback, icon optional).
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$src" -I"$abi" \
  "$here/world_label_test.cpp" -o "$out/world_label_test"
"$out/world_label_test"

# S3, following an entity (M05/M06 mechanics): the watch table on a fake world and storage (serials, leases, same-id
# recreation, a missing transform and its recovery, destroy terminal, quotas, epochs, world stop), the explicit-world reader
# and its layout check against a fake kiln.types, the local store following an entity, and the observers on four threads
# against a Post reader and a capturer.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/anchors_test.cpp" "$src/watch.cpp" "$src/world_read.cpp" "$src/store.cpp" "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" \
  "$src/guard.cpp" -o "$out/anchors_test"
"$out/anchors_test"

# Wire v1 (S7): byte-exact golden frames of the twelve messages and a RECORD, strict reads, a record's meaning.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/wire_test.cpp" "$src/wire.cpp" "$src/text.cpp" -o "$out/wire_test"
"$out/wire_test"

# The link (S7, S8 native): the server layers and the server role against built-in receivers over a fake bridge, network
# and clock: M09, M10, M11, M13 server half, the hosted loopback, follow poses, limits, the error rule, the bridge table.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/link_test.cpp" "$src/server.cpp" "$src/receiver.cpp" "$src/bridge.cpp" "$src/wire.cpp" "$src/catalog.cpp" "$src/store.cpp" \
  "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" "$src/guard.cpp" -o "$out/link_test"
"$out/link_test"

# The glue (markers.cpp) through the core's start, kiln_plugin_main then on_ready, on a fake core for a dedicated server
# and a game client (joined or hosting): on_ready returns on each, and only a client registers for the game's resources.
# Anchors and surfaces are stand-ins (game hooks, render); the link is real. One child process per case.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$here/stubs" -I"$src" \
  -I"$abi" -I"$src/../../third_party" "$here/ready_test.cpp" "$src/markers.cpp" "$src/pins_gate.cpp" "$src/map_hits.cpp" "$src/link.cpp" "$src/server.cpp" "$src/receiver.cpp" "$src/bridge.cpp" \
  "$src/wire.cpp" "$src/catalog.cpp" "$src/store.cpp" "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" "$src/guard.cpp" \
  -o "$out/ready_test"
"$out/ready_test"

# bugs-1206 (owner-retire-p1): the owner-retiring observer and release_owner (markers.cpp, cut out here) over the real
# subscription list and store: the observer never waits for the retiring owner's running callback, none of its callbacks
# starts after it, its later subscribe and bind_owner are refused under their locks, release_owner still waits.
python3 -I - "$src/markers.cpp" "$out/marker_retire_under_test.h" <<'PYCODE'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
a = s.index("KilnResult KILN_CALL t_release_owner(KilnOwner owner) {")
Path(sys.argv[2]).write_text(s[a:s.index("KilnResult KILN_CALL t_catalog_count", a)])
PYCODE
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$out" -I"$src" \
  -I"$abi" "$here/retire_test.cpp" "$src/store.cpp" "$src/events.cpp" "$src/arena.cpp" "$src/text.cpp" "$src/guard.cpp" \
  -o "$out/retire_test"
"$out/retire_test"

# kiln.markers.map v1 (issue 154): the rows a client step put on the map, for Kiln.Map's hit test.
printf '#include "services/kiln_markers_map.h"\n_Static_assert(sizeof(KilnMarkerMapRow) == 176, "row");\n' |
  gcc -std=c11 -Wall -Wextra -pedantic -fsyntax-only -I"$abi" -x c -
echo "PASS kiln_markers_map.h compiles as C11"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/map_hits_test.cpp" "$src/map_hits.cpp" -o "$out/map_hits_test"
"$out/map_hits_test"
# kiln.markers.map v2: the rules on the game's own map rows (lane gel-native-map)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$abi" \
  "$here/game_rows_test.cpp" "$src/game_rows.cpp" -o "$out/game_rows_test"
"$out/game_rows_test"

# The verified build pairs are build record data (catalog.h, since 0.2.0-dev.32.15): the records agree with each other.
python3 -I "$here/map_pair_test.py"

# Read-only static input files: neither executable is ever launched (no Wine).
fail=0
echo "== pins_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
  python3 -I "$here/pins_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE" || fail=1
else
  echo "SKIP personal-pin signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
# issue 163: the map's Remove site (its no-exe checks always; the per-build ones on KILN_CLIENT_EXE)
echo "== map_delete_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} ]]; then
  python3 -I "$here/map_delete_sigdb_test.py" "$KILN_CLIENT_EXE" || fail=1
else
  python3 -I "$here/map_delete_sigdb_test.py" --no-exe || fail=1
fi
python3 -I "$here/map_identity_sigdb_test.py" || fail=1
exit "$fail"
