#!/usr/bin/env bash
# One-shot bring-up / verification / teardown of the Guacamole three-protocol e2e container stack.
#
# Covers: the four services of integration/testdata/guacd-e2e-compose.yml (guacd /
#       sshd / vnc / xrdp) + the three-protocol link cases of guacd_e2e_test.go.
#
# Why this script exists (there used to be only a hand-copied command block in a README):
#   1. `compose up -d` returns while the containers are **not listening yet**;
#      running the cases immediately cannot connect — xrdp's first start takes
#      tens of seconds. The old doc never mentioned "wait for ready", so
#      "stack not up" and "code bug" failed identically; only manual retries
#      could tell them apart.
#   2. The four target endpoints live on four images; any single one failing
#      shows up only as one protocol going red. The script reports explicitly
#      which endpoint is not ready.
#   3. Tri-state self-check: PASS / FAIL / SKIP (unverified) — following the
#      convention of verify-xrecord-desktop.sh and verify-macos-runtime.sh;
#      "could not run" is never reported as a pass.
#
# Usage:
#   scripts/verify-guacd-e2e.sh up       # bring the stack up and wait until all are ready
#   scripts/verify-guacd-e2e.sh test     # run the three-protocol e2e (stack must be ready)
#   scripts/verify-guacd-e2e.sh run      # up + test + automatic down (all in one)
#   scripts/verify-guacd-e2e.sh down     # tear the stack down
#   scripts/verify-guacd-e2e.sh status   # show readiness only
#   scripts/verify-guacd-e2e.sh --keep    # keep the stack after run (for manual reproduction)
set -euo pipefail
cd "$(dirname "$0")/.."

COMPOSE_FILE=orchestrator/server/integration/testdata/guacd-e2e-compose.yml

# Engine detection: require both "the command is installed" and "it supports
# the compose subcommand". command -v alone is not enough — with docker installed
# but no compose v2 plugin (or a broken podman install), the script blows up at
# the compose step with a pile of unrelated "unknown command" noise that misleads.
# Better to report SKIP right away and state exactly what is missing.
ENGINE=""
for candidate in podman docker; do
	if ! command -v "$candidate" >/dev/null 2>&1; then
		continue
	fi
	if "$candidate" compose version >/dev/null 2>&1; then
		ENGINE="$candidate"
		break
	fi
	# Command present but compose unsupported: remember it for an accurate hint when detection ends
	ENGINE_MISSING_COMPOSE="$candidate"
done

# Three-protocol e2e case names (WINGMAN_GUACD_E2E gated, see guacd_e2e_test.go)
E2E_TESTS='TestGuacdE2ESSHLink|TestGuacdE2EVNCLink|TestGuacdE2ERDPLink'

# usage prints the usage text. Explicit help (-h/--help/help) counts as success
# (exit 0); usage errors (unknown subcommand/unknown flag) exit 2 — kept distinct
# from the SKIP(2)/FAIL(1) tri-state of the other verify-*.sh: this is "bad
# usage", not "verification could not run".
usage() {
	local code="${1:-2}"
	sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'
	exit "$code"
}

# ---------- readiness probing ----------
# Port reachability = "container is listening"; it does not equal "protocol
# handshake works" — the e2e cases assert the latter. They are separate because
# the two failures mean different things: a closed port is a stack problem,
# an open port that is not ready is a link problem.
# Readiness targets use two parallel arrays, not declare -A associative arrays:
# macOS ships bash 3.2 without the latter, and `[guacd]=4822` would be parsed as
# an assignment to the unset $guacd, crashing instantly under set -u (CI actually
# showed "verify-guacd-e2e.sh: line 60: guacd: unbound variable"). The crash
# happened after engine detection and before any SKIP branch, so "environment
# missing -> SKIP(2)" got swallowed into exit 1 — the opposite of this script's
# purpose: "could not run" and "has a bug" must never share one presentation.
# The repo's other verify-*.sh likewise avoid associative arrays; this was the
# only exception and has since been fixed.
READY_NAMES=(guacd sshd vnc xrdp)
READY_PORTS=(4822 2222 5901 3389)

# ready_port NAME looks up the port by name (aligned array indices).
ready_port() {
	local i
	for i in "${!READY_NAMES[@]}"; do
		if [[ "${READY_NAMES[$i]}" == "$1" ]]; then
			echo "${READY_PORTS[$i]}"
			return 0
		fi
	done
	return 1
}

# Cold-start budget: xrdp is the slowest (X session cold start measured in tens of seconds)
READY_TIMEOUT="${GUACD_E2E_READY_TIMEOUT:-180}"

port_open() {
	local port="$1"
	# Prefer the bash builtin /dev/tcp; fall back to nc; with neither, exit 2 so the caller reports "tool missing"
	if (exec 3<>"/dev/tcp/127.0.0.1/$port") 2>/dev/null; then
		return 0
	fi
	if command -v nc >/dev/null 2>&1; then
		nc -z -w 2 127.0.0.1 "$port" >/dev/null 2>&1
		return $?
	fi
	return 2
}

require_engine() {
	if [[ -n "$ENGINE" ]]; then
		return 0
	fi
	if [[ -n "${ENGINE_MISSING_COMPOSE:-}" ]]; then
		echo "SKIP: found $ENGINE_MISSING_COMPOSE, but it does not support the 'compose' subcommand"
		echo "      retry after installing the plugin: docker compose version   # or switch to podman compose"
		echo "      for pure-logic verification run directly: cd orchestrator/server && go test ./integration/ -run 'TestGuacE2E' -v"
		exit 2
	fi
	echo "SKIP: podman/docker not found — this script needs a container engine to bring up guacd and the three-protocol target endpoints"
	echo "      for pure-logic verification run directly: cd orchestrator/server && go test ./integration/ -run 'TestGuacE2E' -v"
	exit 2
}

compose() {
	"$ENGINE" compose -f "$COMPOSE_FILE" "$@"
}

# wait_ready blocks until all four ports are reachable; reports which one is missing.
# Returns 1 = timeout (some port unreachable), 2 = probing tool missing (environment problem, not a failure).
wait_ready() {
	local deadline=$((SECONDS + READY_TIMEOUT))
	local pending=("${READY_NAMES[@]}")
	while ((SECONDS < deadline)); do
		local still=()
		for name in "${pending[@]}"; do
			local port
			port="$(ready_port "$name")"
			port_open "$port"
			case $? in
				0) : ;;
				2)
					echo "SKIP: port probing tool missing (neither bash /dev/tcp nor nc available)"
					return 2
					;;
				*) still+=("$name") ;;
			esac
		done
		if ((${#still[@]} == 0)); then
			echo "READY: all four guacd/sshd/vnc/xrdp ports reachable (within ${READY_TIMEOUT}s)"
			return 0
		fi
		pending=("${still[@]}")
		sleep 2
	done
	echo "FAIL: the following ports were not ready within ${READY_TIMEOUT}s:"
	for name in "${pending[@]}"; do
		echo "  - $name (127.0.0.1:$(ready_port "$name"))"
	done
	echo "  troubleshoot: $ENGINE compose -f $COMPOSE_FILE logs --tail 50"
	return 1
}

do_up() {
	require_engine
	echo "==> bringing up the container stack ($ENGINE)"
	# --build: the self-built endpoint images (Dockerfile.sshd/.vnc/.xrdp) are
	# rebuilt from the current Dockerfiles on every run, so a re-run after a
	# Dockerfile change never silently reuses stale images (mutable local tags
	# do not trigger a rebuild on their own).
	compose up -d --build
	echo "==> waiting for ports to be ready (budget ${READY_TIMEOUT}s)"
	if ! wait_ready; then
		return 1
	fi
	# Once ports are reachable, also check container health: port open but healthcheck red must be reported explicitly
	local unhealthy
	unhealthy=$(compose ps --format '{{.Name}} {{.Health}}' 2>/dev/null |
		awk '$2 != "healthy" && $2 != "" {print $1" ("$2")"}' || true)
	if [[ -n "$unhealthy" ]]; then
		echo "WARN: ports are open but the following containers failed their health checks (usually the probe is unavailable inside the image, safe to ignore):"
		echo "  - ${unhealthy//$'\n'/$'\n  - '}"
	fi
}

do_down() {
	require_engine
	echo "==> tearing down the container stack"
	compose down --remove-orphans
}

do_status() {
	require_engine
	local rc=0
	for name in "${READY_NAMES[@]}"; do
		local port
		port="$(ready_port "$name")"
		if port_open "$port"; then
			printf '  %-6s :%s  READY\n' "$name" "$port"
		else
			printf '  %-6s :%s  NOT READY\n' "$name" "$port"
			rc=1
		fi
	done
	return $rc
}

do_test() {
	require_engine
	echo "==> running the three-protocol link cases (WINGMAN_GUACD_E2E=1)"
	if ! wait_ready; then
		return 1
	fi
	cd orchestrator/server
	set +e
	WINGMAN_GUACD_E2E=1 go test ./integration/ -run "$E2E_TESTS" -v -timeout 600s
	local rc=$?
	set -e
	cd - >/dev/null
	return $rc
}

main() {
	local action="${1:-run}"
	local keep=0
	shift || true
	for arg in "$@"; do
		case "$arg" in
			--keep) keep=1 ;;
			*) usage ;;
		esac
	done

	case "$action" in
		up)
			do_up
			;;
		down)
			do_down
			;;
		status)
			do_status
			;;
		test)
			do_test
			;;
		run)
			do_up || exit 1
			local test_rc=0
			do_test || test_rc=$?
			if ((keep == 0)); then
				do_down || true
			else
				echo "--keep: container stack kept (tear down with: scripts/verify-guacd-e2e.sh down)"
			fi
			exit $test_rc
			;;
		-h | --help | help) usage 0 ;;
		*)
			echo "unknown subcommand: $action"
			usage
			;;
	esac
}

main "$@"
