#!/usr/bin/env bash
# The real service with fake game leaves, plus its pure parts. No game or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=/tmp/kiln-queries-tests}"
mkdir -p "$KILN_OUT/queries-tests"
mkdir -p "$KILN_OUT/queries-tests/stubs"
cat >"$KILN_OUT/queries-tests/stubs/windows.h" <<'HEADER'
#pragma once
struct LARGE_INTEGER { long long QuadPart; };
inline int QueryPerformanceFrequency(LARGE_INTEGER* out) { out->QuadPart = 1000000000; return 1; }
inline int QueryPerformanceCounter(LARGE_INTEGER* out) { static long long now = 0; out->QuadPart = ++now; return 1; }
inline unsigned long g_stub_thread_id = 1;
inline unsigned long GetCurrentThreadId() { return g_stub_thread_id; }
HEADER
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$KILN_OUT/queries-tests/stubs" -I"$here/../../../core/abi" \
    -I"$here/.." -I"$here/../../../third_party" "$here/queries_test.cpp" "$here/../path.cpp" "$here/../water.cpp" "$here/../ground.cpp" "$here/../doors.cpp" -pthread -o "$KILN_OUT/queries-tests/queries-test"
"$KILN_OUT/queries-tests/queries-test"
# The playable area and the shroud (kiln#142 G2): production ground.cpp over fake hooks, kiln.types, singletons and FogSample.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$KILN_OUT/queries-tests/stubs" -I"$here/../../../core/abi" \
    -I"$here/.." -I"$here/../../../third_party" "$here/ground_test.cpp" -pthread -o "$KILN_OUT/queries-tests/ground-test"
"$KILN_OUT/queries-tests/ground-test"
# path.cpp's admission (path_submit) against kiln.world's in_program, with the service's globals faked.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$KILN_OUT/queries-tests/stubs" -I"$here/../../../core/abi" \
    -I"$here/.." -I"$here/../../../third_party" "$here/path_submit_test.cpp" -o "$KILN_OUT/queries-tests/path-submit-test"
"$KILN_OUT/queries-tests/path-submit-test"
# Full production path glue; each scenario has fresh process-latched fault/owner state. Engine leaves are fakes.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -I"$KILN_OUT/queries-tests/stubs" -I"$here/../../../core/abi" \
    -I"$here/.." -I"$here/../../../third_party" "$here/path_lifecycle_test.cpp" -o "$KILN_OUT/queries-tests/path-lifecycle-test"
# "-new": the same scenario on server 27054986's GetPathQueryResult record (counter u16 +0x20, result +0x22)
for scenario in extended extended-new lost-stamp feature layout result-layout result-missing gates found partial unsupported empty truncated copy nonfinite no-path \
    cancel-before cancel identity retire world world-result realm grid program fault-defaults fault-create fault-result fault-destroy \
    found-new partial-new no-path-new unsupported-new; do
    "$KILN_OUT/queries-tests/path-lifecycle-test" "$scenario"
done

# Extended records and runtime-reflected creature profiles (shifted layouts).
for test in extended_abi path_profile; do
    g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" \
        "$here/${test}_test.cpp" -o "$KILN_OUT/queries-tests/${test}-test"
    "$KILN_OUT/queries-tests/${test}-test"
done

# Directional doors: real production glue and persisted sidecar I/O over fake world leaves.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -pthread \
    -I"$here/../../../core/abi" -I"$here/../../../third_party" "$here/doors_test.cpp" -o "$KILN_OUT/queries-tests/doors-test"
"$KILN_OUT/queries-tests/doors-test" "$KILN_OUT/queries-tests" \
    "$here/../../../../sigdb/types/server/f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2.json"
