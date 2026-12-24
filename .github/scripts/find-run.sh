#!/usr/bin/env bash
#
# Wait for the run of a workflow that a release is made from and print
# "<run id> <commit>".
#
#   find-run.sh <workflow.yml> <branch or tag> [commit]
#
# With a commit (a release tag), only a run of that commit counts. Without
# one (a dry run on a branch), the newest run on the branch: a push that
# changed nothing for a workflow does not start it. Anything but success
# is an error. Gives up after WAIT_MINUTES (default 90).
#
# Needs GH_TOKEN with actions: read, and GITHUB_REPOSITORY.
#
set -euo pipefail

wf=$1 ref=$2 sha=${3:-}
end=$((SECONDS + ${WAIT_MINUTES:-90} * 60))
while :; do
    line=$(gh run list -R "$GITHUB_REPOSITORY" -w "$wf" -b "$ref" ${sha:+-c "$sha"} -L 20 \
        --json databaseId,headSha,status,conclusion,event \
        -q '[.[] | select(.event == "push" or .event == "workflow_dispatch")][0]
            | select(. != null) | [.databaseId, .headSha, .status, .conclusion] | @tsv') || line=""
    IFS=$'\t' read -r id head status conclusion <<< "$line" || true
    if [ "${status:-}" = completed ]; then
        [ "$conclusion" = success ] || { echo "::error::$wf run $id on $ref: $conclusion" >&2; exit 1; }
        echo "$id $head"
        exit 0
    fi
    [ "$SECONDS" -lt "$end" ] || { echo "::error::no finished run of $wf on $ref ${sha}" >&2; exit 1; }
    echo "$wf on $ref: ${status:-no run yet}, waiting" >&2
    sleep "${POLL_SECONDS:-60}"
done
