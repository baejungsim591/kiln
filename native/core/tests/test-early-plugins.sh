#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail
# native/core/tests/test-early-plugins.sh: which of Kiln's own plugins each start loads (src/early_plugins.h), on the host.
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/kiln-early-plugins-test.XXXXXX")
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++20 -O1 -Wall -Wextra -I"$here/../abi" "$here/early_plugins_test.cpp" -o "$out/early_plugins_test"
"$out/early_plugins_test"
