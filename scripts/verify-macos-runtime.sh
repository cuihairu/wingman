#!/usr/bin/env bash
# macOS runtime platform-feature on-device verification (automation entry for the remaining development-todo items)
#
# Covers the automatable part of the five macOS on-device verification items in
# development-todo:
#   UDS IPC (UnixSocketChannelTest), clipboard (ClipboardTest),
#   CGWindowList screenshots (ScreenTest), FileWatcher (FileWatcherTest),
#   CGEvent input (InputTest).
#
# Environment: macOS + vcpkg (VCPKG_ROOT set). All dependencies come from the
#           vcpkg manifest; a missing VCPKG_ROOT is an explicit error, with no
#           fallback to system libraries.
#
# Usage: scripts/verify-macos-runtime.sh [--build]
#       --build  force reconfigure and rebuild of core_tests (by default it builds only when the binary is missing)
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ "$(uname -s)" != "Darwin" ]]; then
	echo "SKIP: this script is for macOS only (current $(uname -s))"; exit 2
fi
if [[ -z "${VCPKG_ROOT:-}" ]]; then
	echo "FAIL: VCPKG_ROOT is not set — this repo's dependencies are managed by vcpkg, with no fallback to system libraries."
	echo "      install vcpkg first and export VCPKG_ROOT=<path>"; exit 1
fi

ARCH="$(uname -m)"
case "$ARCH" in
	arm64) TRIPLET=arm64-osx ;;
	*)     TRIPLET=x64-osx ;;
esac

BIN=build/lib/wingman/tests/core_tests
if [[ ! -x "$BIN" || "${1:-}" == "--build" ]]; then
	echo "==> building core_tests (first run or --build, triplet=${TRIPLET})"
	cmake -B build \
		-DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
		-DVCPKG_TARGET_TRIPLET="$TRIPLET" \
		-DVCPKG_MANIFEST_FEATURES=tests -DWINGMAN_BUILD_TESTS=ON
	cmake --build build --target core_tests -j"$(sysctl -n hw.ncpu)"
fi

FILTER='ClipboardTest.*:FileWatcherTest.*:ScreenTest.*:InputTest.*:UnixSocketChannelTest.*'
echo "==> running the macOS platform suites (${FILTER})"
set +e
"$BIN" --gtest_filter="$FILTER"
RC=$?
set -e

if [[ $RC -ne 0 ]]; then
	echo "FAIL: the macOS platform suites have failing cases (exit=${RC})"; exit 1
fi
echo "PASS: all automatable macOS verification items passed."
echo "NOTE: the following still require manual observation — CGEvent injection focus/permission feel (accessibility grant),"
echo "      screen-recording permission prompt behavior, notification/system-sleep interactions etc.; confirm them in a real desktop session."
