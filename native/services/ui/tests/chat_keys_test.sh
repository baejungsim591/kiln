#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Focused regression suite for the chat's shared keyboard router and the pad edge tracker; no game or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
out=$KILN_OUT/ui-chat-keys-test
mkdir -p "$out"
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/chat_keys_test.cpp" -o "$out/chat_keys_test"
"$out/chat_keys_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=thread \
    "$here/chat_keys_test.cpp" -o "$out/chat_keys_tsan_test"
"$out/chat_keys_tsan_test"
KILN_OUT="$KILN_OUT" python3 -I "$here/chat_scrollback_test.py"
g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/pad_keys_test.cpp" -o "$out/pad_keys_test"
"$out/pad_keys_test"
echo "chat_keys: all checks passed"
