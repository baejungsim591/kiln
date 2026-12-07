#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# kiln.content: the texts of Kiln's "Missing mod item" (missing_item_texts.h, missing_item_texts_test.cpp): the compiled-in English
# against runtime/locales/en.json, all 11 locale files' placeholders, the locale reader and the description's formatting, on the host.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:?set KILN_OUT to the build directory}"
out=$KILN_OUT/content-tests
mkdir -p "$out"
echo "== missing-item-texts-test (host)"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$here/../../../third_party" \
    "$here/missing_item_texts_test.cpp" -o "$out/missing-item-texts-test"
ASAN_OPTIONS=detect_leaks=0 "$out/missing-item-texts-test" "$here/../../../../runtime/locales" "$out/missing-item-texts-scratch"
