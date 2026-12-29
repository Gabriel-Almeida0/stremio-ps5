#!/usr/bin/env bash
# Offline test of the HDR to SDR tone mapping (src/yuv_convert.cpp), with
# before/after PNGs in ${TMPDIR:-/tmp}/tonemap_test:
#   bash tools/tests/run_tonemap_test.sh [--frame picture.yuv W H]
# (on a Mac: CXX=clang++; the picture is yuv420p10le, as ffmpeg -pix_fmt yuv420p10le -f rawvideo writes it)
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/tonemap_test_bin
pngs=${TMPDIR:-/tmp}/tonemap_test
${CXX:-clang++-18} -std=c++20 -O2 -Wall -Wextra -I"$root/src" -I"$root/third_party/hui/third_party/stb" \
	"$root/tools/tests/tonemap_test.cpp" "$root/src/yuv_convert.cpp" -lpthread -o "$out"
mkdir -p "$pngs"
"$out" "$pngs" "$@"
