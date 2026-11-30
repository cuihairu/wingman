#!/usr/bin/env bash
# C++ line-coverage baseline capture (lcov 1.16 installed locally at ~/.local/opt/lcov-1.16)
#
# Prerequisite: build-cov was configured with global --coverage instrumentation
#       (CMAKE_CXX_FLAGS="--coverage -O0" — the CODE_COVERAGE option alone only
#       instruments the core_tests test code itself, leaving library objects
#       without gcda and inflating the numbers into meaninglessness).
# Usage: scripts/cxx-coverage-baseline.sh   # run from the repo root
#       Point DISPLAY at Xvfb/a desktop to also cover X11 happy paths; no-X cases skip automatically.
set -euo pipefail
cd "$(dirname "$0")/.."

LC=~/.local/opt/lcov-1.16/bin
BIN=build-cov/lib/wingman/tests/core_tests

[[ -x "$BIN" ]] || { echo "core_tests missing, build build-cov first"; exit 1; }

echo "==> full test run (DISPLAY=${DISPLAY:-none})"
# Individual case failures (including known-flaky ones) do not abort the capture:
# gcda is written for whatever code actually ran and stays valid
"$BIN" 2>&1 | tail -3 || echo "(some tests failed, continuing the capture)"

echo "==> lcov capture (gcda files were flushed at process exit)"
# Capture in three parallel subtree jobs, then merge: 148 gcda files (many SFs
# derived from template headers) took >1h single-threaded in practice; three-way
# parallelism cuts wall time to about 1/3. --add-tracefile sums per SF, equivalent
# to a single full capture
"$LC/lcov" --capture --directory build-cov/libs --output-file /tmp/cxx-base-libs.info \
	--gcov-tool "$(command -v gcov)" >/dev/null 2>&1 &
P1=$!
"$LC/lcov" --capture --directory build-cov/lib/wingman/CMakeFiles/wingman.dir \
	--output-file /tmp/cxx-base-prod.info --gcov-tool "$(command -v gcov)" >/dev/null 2>&1 &
P2=$!
"$LC/lcov" --capture --directory build-cov/lib/wingman/tests --output-file /tmp/cxx-base-tests.info \
	--gcov-tool "$(command -v gcov)" >/dev/null 2>&1 &
P3=$!
wait $P1 $P2 $P3
"$LC/lcov" --add-tracefile /tmp/cxx-base-libs.info --add-tracefile /tmp/cxx-base-prod.info \
	--add-tracefile /tmp/cxx-base-tests.info --output-file /tmp/cxx-base.info >/dev/null
"$LC/lcov" --extract /tmp/cxx-base.info "$PWD/lib/wingman/*" "$PWD/apps/*" \
	--output-file /tmp/cxx-prod.info >/dev/null
# the tests directory is test code itself, excluded from the production-coverage scope
"$LC/lcov" --remove /tmp/cxx-prod.info "*/tests/*" \
	--output-file /tmp/cxx-final.info >/dev/null
"$LC/lcov" --list /tmp/cxx-final.info
