#!/usr/bin/env bash
# Crashpad crash-collection acceptance (the frozen entry point of design note docs/design/crash-reporting-design.md §9)
#
# Covers: crash-test command -> deliberate null-pointer crash -> dump written to
#       disk -> symbolization restores the stack (asserts that a
#       testCrashNullPointer frame appears in the stack).
#
# Symbolization tools (installed locally on the dev machine, not in-repo, not in
# CI): dump_syms / minidump-stackwalk (Rust implementations: cargo install
# dump_syms minidump-stackwalk; crashpad official has no matching symbol tool;
# the breakpad ecosystem shares the minidump format, see design note §6).
#
# Without a crashpad build (WINGMAN_ENABLE_CRASHPAD=OFF) or the symbolization
# tools this reports "not verified" (exit 2) rather than passing, so a
# part-missing environment cannot fake green.
#
# Usage: scripts/verify-crashpad.sh [--build]
#       --build  force a rebuild of wingman-agent (by default it builds only when the binary is missing)
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ "$(uname -s)" != "Linux" ]]; then
	echo "SKIP: this script is for Linux only (current $(uname -s))"; exit 2
fi

RUNTIME=build/apps/agent/wingman-agent
HANDLER=build/apps/agent/crashpad_handler
DUMP_SYMS="${DUMP_SYMS:-$HOME/.cargo/bin/dump_syms}"
STACKWALK="${STACKWALK:-$HOME/.cargo/bin/minidump-stackwalk}"

if [[ ! -x "$DUMP_SYMS" || ! -x "$STACKWALK" ]]; then
	echo "SKIP: symbolization tools missing ($DUMP_SYMS / $STACKWALK)."
	echo "      install on the dev machine: cargo install dump_syms minidump-stackwalk"; exit 2
fi

if [[ ! -x "$RUNTIME" || "${1:-}" == "--build" ]]; then
	echo "==> building wingman-agent (first run or --build; WINGMAN_ENABLE_CRASHPAD defaults on for Linux)"
	cmake -B build >/dev/null
	cmake --build build --target wingman-agent -j"$(nproc)"
fi
if [[ ! -x "$HANDLER" ]]; then
	echo "SKIP: crashpad_handler was not produced with the artifacts — WINGMAN_ENABLE_CRASHPAD is not enabled in this build"; exit 2
fi

# Isolated data directory: acceptance does not read/write the real ~/.local/share/wingman
XDG_DATA_HOME=$(mktemp -d /tmp/wingman-crashpad-verify.XXXXXX)
SYMROOT=$(mktemp -d /tmp/wingman-crashpad-syms.XXXXXX)
LOG="$XDG_DATA_HOME/crash-test.log"
trap 'rm -rf "$XDG_DATA_HOME" "$SYMROOT"' EXIT
export XDG_DATA_HOME

echo "==> triggering crash-test (deliberate null pointer, abnormal process exit expected)"
set +e
"$RUNTIME" crash-test > "$LOG" 2>&1
RC=$?
set -e
grep -E 'Crash reporting|crash-test' "$LOG" || true
if [[ $RC -eq 0 ]]; then
	echo "FAIL: crash-test exited normally (exit=0), no crash triggered"; exit 1
fi
if ! grep -q 'Crash reporting enabled' "$LOG"; then
	echo "FAIL: crashpad initialization did not succeed (log lacks the enabled line), full log:"; cat "$LOG"; exit 1
fi

CRASH_DIR="$XDG_DATA_HOME/wingman/crashes"
# Fork database layout: new/ (being written) -> pending/ (fully flushed, final
# state without upload) -> completed/ (after upload); a complete dump is
# judged by a non-empty file, empty shell files do not count
DUMP=$(find "$CRASH_DIR" -name '*.dmp' -size +1k 2>/dev/null | head -1 || true)
if [[ -z "$DUMP" ]]; then
	echo "FAIL: no complete dump on disk after the crash (no non-empty .dmp under $CRASH_DIR)"; exit 1
fi
echo "==> dump on disk: $DUMP ($(stat -c%s "$DUMP") bytes, exit=$RC)"

echo "==> symbolize (dump_syms -> minidump-stackwalk)"
"$DUMP_SYMS" --store "$SYMROOT" "$RUNTIME" >/dev/null
"$STACKWALK" --human "$DUMP" "$SYMROOT" > "$SYMROOT/stackwalk.txt" 2>/dev/null
sed -n '/^Crash reason\|^Crash address/,+0p' "$SYMROOT/stackwalk.txt" || true

if grep -q 'testCrashNullPointer' "$SYMROOT/stackwalk.txt"; then
	echo "PASS: dump written + symbolization restored the testCrashNullPointer call stack."
else
	echo "FAIL: no testCrashNullPointer frame in the symbolized stack, full output:"
	sed -n '1,40p' "$SYMROOT/stackwalk.txt"; exit 1
fi
