#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# EMF's Lua host tests (doctest, a fake EmfApi; no game, no kiln-emf) under Wine. Build emf-lua-host-test into KILN_OUT
# first (native/build.sh emf-lua-host-test). Wine needs a UTF-8 locale: one case loads a mod from a folder named "æøå".
set -euo pipefail
: "${KILN_OUT:?set KILN_OUT to the build directory}"
exe=$KILN_OUT/cmake/bin/emf-test/emf-lua-host-test.exe
work=$(mktemp -d "$KILN_OUT/emf-lua-host-test.XXXXXX")
export WINEPREFIX=$work/wine WINEDEBUG=-all LANG=C.UTF-8 LC_ALL=C.UTF-8
cd "$work"
timeout 600s wine "$exe" "$@"
