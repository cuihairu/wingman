#!/usr/bin/env bash
# Secret-vault touchpoint scan (the re-runnable check for todo.md 2026-10-11
# "vault abstraction" acceptance item 2): server business code must not read
# plaintext credentials straight from env/config — everything goes through the
# internal/vault Provider. Any credential-shaped os.Getenv read outside the
# allowlist (bootstrap tier) errors out with exit 1.
#
# Bootstrap-tier allowlist (predates the vault, structurally cannot be routed
# through it; rationale in docs/vault-provider-design.md §5):
#   WINGMAN_JWT_SECRET      JWT signing key (precondition for the vault's own auth)
#   WINGMAN_AGENT_TOKENS    agent registration allowlist (connection auth precedes the vault)
#   WINGMAN_ADMIN_PASSWORD  first-admin bootstrap (no users yet, nothing for the vault to look up)
#
# bash 3.2 compatible (macOS CI): POSIX constructs only, no associative arrays/maps.
set -euo pipefail
cd "$(dirname "$0")/.."

hits=$(grep -rn --include='*.go' -E 'os\.Getenv|getenv\(' orchestrator/server |
  grep -v '_test.go' |
  grep -iE 'SECRET|TOKEN|PASSWORD|PASSWD|API_?KEY|CREDENTIAL|WEBHOOK|SMTP' |
  grep -v -e 'WINGMAN_JWT_SECRET' -e 'WINGMAN_AGENT_TOKENS' -e 'WINGMAN_ADMIN_PASSWORD' ||
  true)

if [ -n "$hits" ]; then
  echo "vault touchpoint scan: plaintext credential env reads outside the boot-tier allowlist:"
  echo "$hits"
  echo ""
  echo "new credential surfaces must go through internal/vault Provider,"
  echo "or be added to the boot-tier allowlist with justification in"
  echo "docs/vault-provider-design.md"
  exit 1
fi

echo "vault touchpoint scan: clean (boot-tier allowlist only)"
