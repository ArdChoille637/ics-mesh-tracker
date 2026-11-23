#!/usr/bin/env bash
# Host-side unit tests for firmware logic that has no Arduino/ESP32 dependency
# (header-only pieces under firmware/src/). No PlatformIO needed — just g++.
#
#   firmware/host_tests/run.sh            # build + run everything
#   CXX=clang++ firmware/host_tests/run.sh
#
# Deliberately NOT under firmware/test/: that directory is PlatformIO's test
# runner root and would try to build these as on-device Unity suites.
# test_team_batch also runs once more under ThreadSanitizer (when the toolchain
# ships it) because the aggregator is shared between the WiFi and loop tasks.
set -euo pipefail
cd "$(dirname "$0")"
CXX="${CXX:-g++}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FLAGS=(-std=c++17 -O1 -g -Wall -Wextra -Werror -pthread)

for t in test_team_batch test_html_escape; do
  echo "== $t"
  "$CXX" "${FLAGS[@]}" "$t.cpp" -o "$OUT/$t"
  "$OUT/$t"
done

echo "== test_team_batch (ThreadSanitizer)"
if "$CXX" "${FLAGS[@]}" -fsanitize=thread test_team_batch.cpp -o "$OUT/tsan" 2>/dev/null; then
  "$OUT/tsan"
else
  echo "   (skipped: toolchain has no -fsanitize=thread)"
fi
