#!/usr/bin/env bash
# Platform boundary guard (thin-layer discipline, P0)
#
# Rule: platform-specific macros (_WIN32/__APPLE__/__linux__/__ANDROID__ etc.)
#       may appear only in the implementation layer lib/wingman/src/platform/;
#       the common layer (including the interface layer include/wingman/platform/,
#       libs/*, apps/* production code) must contain zero platform macros.
#       Migration-period legacy debt lives in
#       scripts/platform_boundary_allowlist.txt (shrink-only, never grows).
# Spec: docs/platform-abstraction-design.md §8 (thin-layer discipline and the platform boundary guard)
#
# Usage: scripts/check_platform_boundary.sh    # dependency-free, runs directly on CI ubuntu
#       Scan scope is production code; tests/ directories are not scanned
#       (tests may use platform macros freely).
set -euo pipefail
cd "$(dirname "$0")/.."

# A platform identifier inside a conditional preprocessing directive counts as a hit (#ifdef/#ifndef/#if/#elif)
PATTERN='^[[:space:]]*#[[:space:]]*(ifdef|ifndef|if|elif)[[:space:](].*(_WIN32|_WIN64|WIN32|__APPLE__|__ANDROID__|__linux__|_MSC_VER|LINUX_PLATFORM)'

ALLOWLIST="scripts/platform_boundary_allowlist.txt"

# Scan scope: C++ production code; excludes the platform implementation layer and all tests directories
mapfile -t files < <(git ls-files -- \
	'*.cpp' '*.cc' '*.cxx' '*.c' '*.hpp' '*.hh' '*.h' '*.mm' '*.m' \
	| grep -E '^(lib/wingman/src|lib/wingman/include|libs/|apps/)' \
	| grep -v '^lib/wingman/src/platform/' \
	| grep -v '^libs/transport/src/platform/' \
	| grep -vE '(^|/)tests?/')

hits=$(mktemp)
trap 'rm -f "$hits" "$hits.viol"' EXIT
: > "$hits"
for f in "${files[@]}"; do
	grep -nE "$PATTERN" -- "$f" 2>/dev/null | sed "s|^|$f:|" >> "$hits" || true
done

# Reconcile against the allowlist: files listed there are migration-period debt, everything else is a violation
awk -F: '
	NR == FNR { if ($0 != "") allowed[$1] = 1; next }
	!($1 in allowed) { print }
' "$ALLOWLIST" "$hits" > "$hits.viol" 2>/dev/null || cp "$hits" "$hits.viol"

if [ -s "$hits.viol" ]; then
	echo "✗ platform boundary violation: platform macros in the common layer, and not in the migration allowlist"
	echo
	cat "$hits.viol"
	echo
	echo "how to fix: move the implementation into lib/wingman/src/platform/<os>/ (thin layer),"
	echo "or add it to scripts/platform_boundary_allowlist.txt with maintainer approval (shrink-only, never grows)."
	exit 1
fi

echo "✓ platform boundary check passed: scanned ${#files[@]} files; all $(wc -l < "$hits") platform-macro sites are inside src/platform/ or the migration allowlist."
