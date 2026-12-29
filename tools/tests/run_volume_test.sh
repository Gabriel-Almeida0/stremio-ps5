#!/usr/bin/env bash
# Offline test of the player's volume and its soft clip (src/volume.h):
#   bash tools/tests/run_volume_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/volume_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" "$root/tools/tests/volume_test.cpp" -o "$out"
"$out"
