#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Greeneye mods' hooks in kiln.hooks' chain (chain_test.cpp): hot.cpp, the production hook owner, against the real registry
# engine, nine scenarios in one process under plain Wine, no game. Exit code 0 = every check passed.
#   KILN_OUT=<build dir> native/plugins/greeneye/tests/chain.sh [scenario]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
export KILN_OUT=${KILN_OUT:-$here/../../../build}
"$here/../../../build.sh" greeneye-chain-test >/dev/null
exe=$KILN_OUT/cmake/bin/greeneye-tests/greeneye-chain-test.exe
export WINEPREFIX=$KILN_OUT/greeneye-tests-pfx WINEDEBUG=-all WINEDLLOVERRIDES="mscoree=;mshtml=;winedbg.exe=d"
# no window may reach the desktop: an unset WAYLAND_DISPLAY means the desktop's wayland-0
unset DISPLAY; export WAYLAND_DISPLAY=kiln-no-display
mkdir -p "$WINEPREFIX"
[[ -f $WINEPREFIX/system.reg ]] || wine wineboot -i >/dev/null 2>&1
cd "$KILN_OUT"  # the stand-in mods' hotload.status has no folder to go to; nothing is written
echo "== greeneye-chain-test ${1:-}"
wine "$exe" "$@"
