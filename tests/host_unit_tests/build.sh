#!/usr/bin/env bash
# Build and run the ba8206 host unit tests.
# Compiles the (reviewed) component (ba8206.cpp) against minimal ESPHome stubs placed first
# on the include path, links a doctest-free test binary, runs it.
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
COMP="$REPO/esphome/components/ba8206"
STUBS="$HERE/stubs"
CXX="${CXX:-g++}"

echo ">> compiling"
"$CXX" -std=gnu++20 -O0 -g \
  -I "$STUBS" \
  -I "$COMP" \
  "$HERE/test_main.cpp" "$COMP/ba8206.cpp" \
  -o "$HERE/test_host" 2> "$HERE/.build.log" || { cat "$HERE/.build.log"; exit 1; }

echo ">> running"
"$HERE/test_host"