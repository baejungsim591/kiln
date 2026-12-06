#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host test of EMF's own loader found in the process under any file name (src/emf_loader.h), with ASan/UBSan. No Wine
# and no game are needed:
#   native/core/tests/test-emf-loader.sh
# Build output: $KILN_OUT/emf-loader-test (KILN_OUT default native/build). CXX: the host compiler.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${KILN_OUT:-$here/../../build}/emf-loader-test
mkdir -p "$out"
cxx=${CXX:-$(command -v clang++ || command -v g++)}
"$cxx" -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$here/../src" -o "$out/emf_loader_test" "$here/emf_loader_test.cpp"
"$out/emf_loader_test"
python3 -I "$here/emf_handoff_test.py" "$here/../src" "$out"
