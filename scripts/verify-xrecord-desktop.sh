#!/usr/bin/env bash
# XRecord macro-recording real-desktop verification (automation entry for the remaining development-todo items)
#
# Covers: the XRecord happy-path loop — after start, keys are injected via XTest
#       and capture plus JSON serialization are asserted. Maps to the
#       RecorderX11E2E.* cases of core_tests (recorder_x11_e2e_test.cpp).
#
# Environment: Linux + X server (with the RECORD extension). After the
#           2026-09-24 fix of the recording startup race, Xvfb (RECORD 1.13)
#           was verified to work (2026-09-30, PASS proven on this machine with
#           DISPLAY=Xvfb); with no DISPLAY, or when all cases SKIP, this
#           reports "not verified" (exit 2) rather than passing, so a headless
#           environment cannot fake green.
#
# Usage: scripts/verify-xrecord-desktop.sh [--build]
#       --build  force reconfigure and rebuild of core_tests (by default it builds only when the binary is missing)
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ "$(uname -s)" != "Linux" ]]; then
	echo "SKIP: this script is for Linux only (current $(uname -s))"; exit 2
fi
if [[ -z "${DISPLAY:-}" ]]; then
	echo "SKIP: DISPLAY is empty — run this from a terminal inside a real desktop X session"; exit 2
fi

BIN=build/lib/wingman/tests/core_tests
if [[ ! -x "$BIN" || "${1:-}" == "--build" ]]; then
	echo "==> building core_tests (first run or --build)"
	cmake -B build \
		-DVCPKG_MANIFEST_FEATURES=tests -DWINGMAN_BUILD_TESTS=ON >/dev/null
	cmake --build build --target core_tests -j"$(nproc)"
fi

echo "==> running RecorderX11E2E.* (DISPLAY=$DISPLAY)"
set +e
OUT=$("$BIN" --gtest_filter='RecorderX11E2E.*' 2>&1)
RC=$?
set -e
echo "$OUT" | grep -E '^\[ (RUN|OK|FAILED|SKIPPED)' || true

PASSED=$(echo "$OUT" | grep -cE '^\[  PASSED  \] [1-9]' || true)
if echo "$OUT" | grep -q '\[  FAILED  \]' || [[ $RC -ne 0 ]]; then
	echo "FAIL: XRecord real-desktop verification failed (exit=$RC)"; exit 1
fi
if [[ "$PASSED" -eq 0 ]]; then
	echo "SKIP: all cases skipped — no X server in this environment, or the RECORD extension is unavailable."
	echo "      note: Xvfb+RECORD 1.13 was verified to work (after the 2026-09-24 startup-race fix); an all-skip usually means not in an X environment."
	echo "      re-run this script in an environment with an X server and RECORD (real desktop, or Xvfb configured with RECORD)."; exit 2
fi
echo "PASS: XRecord capture + JSON serialization loop verified."
