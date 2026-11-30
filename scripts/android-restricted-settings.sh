#!/usr/bin/env bash
# Android 13+ restricted settings (ACCESS_RESTRICTED_SETTINGS) pre-grant tool (A3 deployment experience).
#
# Background: since Android 13 (API 33), sideloaded apps have accessibility and
#       similar services blocked by "restricted settings" — the toggle cannot be
#       flipped in system settings, the top out-of-box failure source for the
#       on-device agent (mobile-support-feasibility.md §5.2, risk: high).
#       This script idempotently automates the "adb pre-grant" tier of the fix.
#
# Boundary (design decision mobile-automation-design.md D7): adb exists only on
#       the deployment/one-time grant path — this script plus the doc, never at
#       runtime.
#
# Tri-state convention (same as verify-*.sh): PASS=0 / FAIL=1 / SKIP (unverified)=2.
#       "Could not run" (no adb / no device) is SKIP, never conflated with "check failed".
#
# Usage:
#   scripts/android-restricted-settings.sh check    # check pre-grant status (default)
#   scripts/android-restricted-settings.sh allow    # idempotent pre-grant (re-verified after allow)
#   scripts/android-restricted-settings.sh revoke   # restore to default
#   scripts/android-restricted-settings.sh status   # print current status only
# Environment variables:
#   WINGMAN_ANDROID_PKG  target package name (default com.wingman.agent)
#   ANDROID_SERIAL       pick a serial among multiple devices (native adb; this script ignores it)
#
# Manual allow (single device) and Device Owner (fleet enrollment) steps are in the guide:
#   docs/guides/android-restricted-settings.md
set -euo pipefail

PKG="${WINGMAN_ANDROID_PKG:-com.wingman.agent}"

# usage prints the usage text. Explicit help (-h/--help/help) counts as success
# (exit 0); usage errors (unknown subcommand/extra args) exit 2 — kept distinct
# from the tri-state SKIP(2): this is "bad usage", not "verification could not run".
usage() {
	local code="${1:-2}"
	sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'
	exit "$code"
}

# Engine detection: command -v only (this script needs no subcommand-level
# probing of adb; the get-state device check happens in require_device).
ADB_BIN=""
if command -v adb >/dev/null 2>&1; then
	ADB_BIN="$(command -v adb)"
fi

skip_no_adb() {
	echo "SKIP: adb not found — this script only does the one-time deployment pre-grant (never in the runtime)"
	echo "      install platform-tools and retry; without adb, allow manually per the guide: docs/guides/android-restricted-settings.md"
	exit 2
}

require_adb() {
	if [[ -z "$ADB_BIN" ]]; then
		skip_no_adb
	fi
}

# device_state prints the adb get-state result (empty on failure).
device_state() {
	"$ADB_BIN" get-state 2>/dev/null || true
}

# require_device: no authorized device means "environment not ready" -> SKIP(2),
# not FAIL — "could not run" is neither pass nor fail (same engine-absence stance
# as verify-guacd-e2e.sh).
require_device() {
	require_adb
	if [[ "$(device_state)" != "device" ]]; then
		echo "SKIP: adb is installed but no authorized device found (see adb devices; a physical device needs USB debugging plus the authorization prompt, an emulator needs to be started first)"
		exit 2
	fi
}

# device_sdk prints the API level (0 when unreadable; not a SKIP basis — when the
# prop read fails the appops result is still valid, keep checking).
device_sdk() {
	local sdk
	sdk="$("$ADB_BIN" shell getprop ro.build.version.sdk 2>/dev/null | tr -d '\r' | grep -E '^[0-9]+$' || true)"
	echo "${sdk:-0}"
}

# require_installed: package not installed means an unmet deploy prerequisite -> FAIL(1) (actionable: install the APK first).
require_installed() {
	local out
	if ! out="$("$ADB_BIN" shell pm path "$PKG" 2>/dev/null)" || [[ "$out" != *"package:"* ]]; then
		echo "FAIL: ${PKG} is not installed on the device (install the APK before pre-granting; fleet deployment path in docs/guides/android-restricted-settings.md)"
		return 1
	fi
}

# appops_value prints the current ACCESS_RESTRICTED_SETTINGS value (allow/default/ignore;
# empty string when unreadable, treated as "not granted"). tr strips \r: adb shell
# output carries CRLF line endings on some hosts. The value is extracted via
# parameter expansion rather than sed — avoids line-prefix parsing issues (see e8dc57c).
appops_value() {
	local raw
	raw="$("$ADB_BIN" shell appops get "$PKG" ACCESS_RESTRICTED_SETTINGS 2>/dev/null |
		tr -d '\r' | grep 'ACCESS_RESTRICTED_SETTINGS' | head -n 1 || true)"
	echo "${raw##*: }"
}

set_appops() {
	"$ADB_BIN" shell appops set "$PKG" ACCESS_RESTRICTED_SETTINGS "$1"
}

do_check() {
	require_device
	local sdk
	sdk="$(device_sdk)"
	if ((sdk > 0 && sdk < 33)); then
		echo "PASS: device API $sdk < 33 (Android 12-), not subject to restricted settings"
		return 0
	fi
	require_installed || return 1
	local value
	value="$(appops_value)"
	if [[ "$value" == "allow" ]]; then
		echo "PASS: ACCESS_RESTRICTED_SETTINGS for $PKG is pre-granted (allow) — restricted services such as accessibility can be enabled directly in settings"
		return 0
	fi
	echo "FAIL: $PKG is not pre-granted (current ${value:-default}) — Android 13+ blocks restricted settings for sideloaded apps by default; the accessibility toggle will not open"
	echo "      fix: scripts/android-restricted-settings.sh allow; or allow manually (App info -> ⋮ -> Allow restricted settings)"
	return 1
}

do_allow() {
	require_device
	require_installed || return 1
	set_appops allow
	local value
	value="$(appops_value)"
	if [[ "$value" == "allow" ]]; then
		echo "PASS: pre-granted and re-verified (idempotent, safe to re-run): appops set $PKG ACCESS_RESTRICTED_SETTINGS allow"
		return 0
	fi
	echo "FAIL: post-grant re-check is still ${value:-default} — some ROMs do not support this appop; fall back to manual allow (docs/guides/android-restricted-settings.md)"
	return 1
}

do_revoke() {
	require_device
	require_installed || return 1
	set_appops default
	echo "PASS: restored to default (appops set $PKG ACCESS_RESTRICTED_SETTINGS default)"
	return 0
}

do_status() {
	require_device
	require_installed || return 1
	local sdk value
	sdk="$(device_sdk)"
	value="$(appops_value)"
	echo "package : $PKG"
	echo "API level: ${sdk:-unknown}"
	echo "restricted setting: ${value:-unknown (no appops output)}"
	if ((sdk > 0 && sdk < 33)); then
		echo "note     : API < 33, not subject to restricted settings"
	fi
	return 0
}

main() {
	local action="${1:-check}"
	if [[ "$#" -gt 1 ]]; then
		usage
	fi
	case "$action" in
		check) do_check ;;
		allow) do_allow ;;
		revoke) do_revoke ;;
		status) do_status ;;
		-h | --help | help) usage 0 ;;
		*)
			echo "unknown subcommand: $action"
			usage
			;;
	esac
}

main "$@"
