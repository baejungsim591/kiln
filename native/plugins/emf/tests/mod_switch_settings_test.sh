#!/usr/bin/env bash
# Focused settings regression entry point for the shared native runner (no game or Wine).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
mkdir -p "$KILN_OUT/emf-settings-test"
python3 -I "$here/mod_switch_settings_test.py" "$here/../src" "$KILN_OUT/emf-settings-test"
