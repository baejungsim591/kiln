#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host tests of kiln.map v1 (services/ui_map.cpp; GitHub issue 154) with ASan/UBSan, a C compile of its public header,
# and the offline checks of its sigdb definitions against the client exe (skipped without one):
#   native/core/tests/test-ui-map.sh
# the static proofs of kiln.map v2's control on the measured clients (map_control_sigdb_test.py) and of its read of the
# game's marker under the cursor (map_hover_sigdb_test.py; both skipped without them); kiln.map v4's layers: the pure
# parts (map_layers_test.cpp, also under TSan) and the static proofs of their sites (map_layers_sigdb_test.py).
# Build output: $KILN_OUT/core-tests (KILN_OUT default native/build).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/core-tests
mkdir -p "$out"
cxx=${CXX:-$(command -v clang++ || command -v g++)}
cc=${CC:-$(command -v clang || command -v gcc)}
printf '#include "services/kiln_map.h"\nint kiln_map_header_ok;\n' |
  "$cc" -std=c11 -Wall -Wextra -Werror -pedantic -fsyntax-only -I"$here/../abi" -x c -
echo "kiln_map.h: compiles as C11"
flags=(-std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined
       -I"$here/stubs" -I"$here/../abi" -I"$here/../src/services")
"$cxx" "${flags[@]}" -o "$out/ui_map_test" "$here/ui_map_test.cpp"
timeout 300 "$out/ui_map_test"
# kiln.map v3's pure parts (the explored map's texels, the zoom steps' window; lane gel-native-map)
"$cxx" "${flags[@]}" -o "$out/map_native_test" "$here/map_native_test.cpp"
timeout 60 "$out/map_native_test"
# kiln.map v4's pure parts (map layers, kiln#184 lane b): with ASan/UBSan, then again under TSan (the slots from four
# threads while the main thread draws)
"$cxx" "${flags[@]}" -o "$out/map_layers_test" "$here/map_layers_test.cpp"
timeout 120 "$out/map_layers_test"
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread -I"$here/stubs" -I"$here/../abi" -I"$here/../src/services" \
  -o "$out/map_layers_test-tsan" "$here/map_layers_test.cpp"
timeout 300 "$out/map_layers_test-tsan"
python3 -I "$here/map_view_sigdb_test.py"
python3 -I "$here/map_control_sigdb_test.py"
python3 -I "$here/map_hover_sigdb_test.py"
python3 -I "$here/map_native_sigdb_test.py"
python3 -I "$here/map_layers_sigdb_test.py"
