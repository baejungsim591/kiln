#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Filtered chat privacy checks; tools/win1 native <wt> ui/chat_privacy runs these in WSL.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
export KILN_OUT=$KILN_OUT/ui-chat-privacy-test PYTHONDONTWRITEBYTECODE=1
mkdir -p "$KILN_OUT"
trap 'rm -rf -- "$KILN_OUT"' EXIT
python3 -I "$here/chat_history_write_test.py"
for name in chat_history_test chat_store_test chat_log_test; do
    g++ -std=c++20 -O1 -g -Wall -Wextra -Werror -pthread \
        -fsanitize=address,undefined -fno-sanitize-recover=all -I"$here/../../../third_party" \
        "$here/$name.cpp" -o "$KILN_OUT/$name"
    "$KILN_OUT/$name"
    echo "$name: passed"
done
for scan in chat_scrollback_test.py chat_pad_dispatch_test.py chat_sigdb_test.py chat_colors_guard_test.py; do
    python3 -I "$here/$scan"
done
