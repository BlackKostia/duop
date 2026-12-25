#!/usr/bin/env bash
# scripts/ci_say.sh NAME COMMAND...: runs it; in GitHub Actions a failure also shows its last lines in the summary of the run,
# where they can be read without an account. The exit status is that of the command.
set -uo pipefail
name="$1"
shift
log="$(mktemp)"
trap 'rm -f "$log"' EXIT
"$@" 2>&1 | tee "$log"
rc=${PIPESTATUS[0]}
if ((rc)) && [[ -n "${GITHUB_ACTIONS:-}" ]]; then
    text="$(tail -n 60 "$log" | cut -c1-200 | tail -c 3500)"
    text="${text//'%'/%25}"
    text="${text//$'\r'/}"
    echo "::error title=$name::${text//$'\n'/%0A}"
fi
exit "$rc"
