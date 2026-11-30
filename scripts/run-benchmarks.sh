#!/usr/bin/env bash
# Build (on demand) and run all benchmarks, printing results with machine context.
# Usage: scripts/run-benchmarks.sh [build-dir] (default build-ml; it must already
#   be configured with the usual vcpkg toolchain — this script only reconfigures
#   by appending -DWINGMAN_BUILD_BENCHMARKS=ON)
# Note: vision_bench needs a usable display (local recipe: Xvfb :99 + DISPLAY=:99).
#   Absolute numbers are highly host-load sensitive (on a shared machine the
#   wall/CPU ratio is the load factor); compare laterally only in same-machine,
#   same-load pairs; baseline records live in docs/benchmarks.md.
set -euo pipefail

BUILD_DIR="${1:-build-ml}"
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$REPO_ROOT"

TOOLCHAIN="${CMAKE_TOOLCHAIN_FILE:-$HOME/vcpkg/scripts/buildsystems/vcpkg.cmake}"
TRIPLET="${VCPKG_TARGET_TRIPLET:-x64-linux}"

if ! grep -q "WINGMAN_BUILD_BENCHMARKS:BOOL=ON" "$BUILD_DIR/CMakeCache.txt" 2>/dev/null; then
    echo ">> configuring $BUILD_DIR with WINGMAN_BUILD_BENCHMARKS=ON"
    cmake -B "$BUILD_DIR" \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
        -DVCPKG_TARGET_TRIPLET="$TRIPLET" \
        -DCMAKE_BUILD_TYPE=Release \
        -DWINGMAN_BUILD_BENCHMARKS=ON
fi

TARGETS=(kvstore_bench event_hub_bench matcher_bench lua_bench)
if grep -q "WINGMAN_HAS_OPENCV:INTERNAL=1" "$BUILD_DIR/CMakeCache.txt" 2>/dev/null; then
    TARGETS+=(vision_bench)
fi

echo ">> building: ${TARGETS[*]}"
cmake --build "$BUILD_DIR" --target "${TARGETS[@]}"

BENCH_BIN="$BUILD_DIR/lib/wingman/tests/benchmarks"

echo
echo "== machine context =="
echo "date: $(date -Is)"
echo "kernel: $(uname -r)  load: $(cut -d' ' -f1-3 /proc/loadavg)"
if command -v lscpu >/dev/null 2>&1; then
    echo "cpu: $(lscpu | awk '/Model name/ {$1=$2=""; sub(/^  */, ""); print}')"
fi
echo "cpu cores: $(nproc)"
# matcher_bench readings vary with the parallelism (unset=auto=cpu cores; 0/1=serial; N>=2=forces N threads)
echo "matcher threads: ${WINGMAN_MATCHER_THREADS:-<unset=auto>}"

for t in "${TARGETS[@]}"; do
    echo
    echo ">> run $t"
    DISPLAY="${DISPLAY:-:99}" "$BENCH_BIN/$t"
done
