#!/bin/bash
set -e
cd "$(dirname "$0")"
OUT="$(mktemp -d)"
c++ -std=c++17 -Wall -Wextra -fsanitize=undefined,address test_core.cpp ../../lib/mkcore/mkcore.cpp -o "$OUT/t"
"$OUT/t"
rm -r "$OUT"
