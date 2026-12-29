#!/usr/bin/env bash
# Adding a title to the library and taking it out, as stremio-core does, and undoing it when the account refuses.
#   bash tools/tests/run_library_item_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/library_item_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/gl" -I"$root/third_party" "$root/tools/tests/library_item_test.cpp" "$root/gl/library_item.cpp" "$root/src/util.cpp" ${LIB_FLAGS:--lz -lcrypto} -o "$out"
"$out"
