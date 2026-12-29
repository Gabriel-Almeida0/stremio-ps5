#!/usr/bin/env bash
# Offline test of the player's picture controls (ui/picture.hpp, ui/picture_prefs.hpp):
#   bash tools/tests/run_picture_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/picture_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/ui" -I"$root/third_party" "$root/tools/tests/picture_test.cpp" -o "$out"
"$out"
