#!/bin/sh
set -eu

TOKEN='__VIBEGUARD_TOKEN__'
POLICY=${VIBEGUARD_POLICY:-deprioritize}

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <base-ref> <head-ref>" >&2
    exit 2
fi
BASE=$1
HEAD=$2

for ref in "$BASE" "$HEAD"; do
    if ! git rev-parse --verify --quiet "$ref^{commit}" >/dev/null; then
        echo "vibeguard: cannot resolve '$ref'; is the full history checked out?" >&2
        exit 2
    fi
done

set -- . \
    ':(exclude,glob)**/AGENTS.md' \
    ':(exclude).github/vibeguard' \
    ':(exclude).forgejo/vibeguard' \
    ':(exclude).gitea/vibeguard' \
    ':(exclude).gitlab/vibeguard' \
    ':(exclude).bitbucket/vibeguard' \
    ':(exclude).github/workflows/vibeguard.yml' \
    ':(exclude).gitea/workflows/vibeguard.yml' \
    ':(exclude).forgejo/workflows/vibeguard.yml' \
    ':(exclude).gitlab/vibeguard.gitlab-ci.yml' \
    ':(exclude)bitbucket-pipelines.yml'

added_hits() {
    awk -v t="$TOKEN" '
        /^\+\+\+ / { file = substr($0, 7); next }
        /^\+/ && index($0, t) { print file ": " substr($0, 2) }
    '
}

found=0
commits=''

for sha in $(git rev-list --no-merges "$HEAD" --not "$BASE"); do
    flagged=0
    if git log -1 --format=%B "$sha" | grep -qF -- "$TOKEN"; then
        flagged=1
    elif [ -n "$(git show -U0 --format= --no-color --no-ext-diff "$sha" -- "$@" | added_hits)" ]; then
        flagged=1
    fi
    if [ "$flagged" -eq 1 ]; then
        echo "vibeguard: commit $sha contains the token"
        commits="$commits- \`$(git log -1 --format='%h' "$sha")\` $(git log -1 --format='%s' "$sha")
"
        found=1
    fi
done

hits=$(git diff -U0 --no-color --no-ext-diff "$BASE...$HEAD" -- "$@" | added_hits)
if [ -n "$hits" ]; then
    echo "vibeguard: the token was added in these changes:"
    printf '%s\n' "$hits" | sed 's/^/  /'
    found=1
fi

if [ -n "${VIBEGUARD_PR_BODY:-}" ] &&
    printf '%s' "$VIBEGUARD_PR_BODY" | grep -qF -- "$TOKEN"; then
    echo "vibeguard: the token is present in the PR body"
    found=1
fi

if [ "$found" -eq 0 ]; then
    echo "vibeguard: no token found"
    exit 0
fi

# Build the message
if [ -n "$commits" ]; then
    message="Vibeguard detects that this PR almost certainly contains vibecoded commits:

$commits"
else
    message="Vibeguard detects that this PR was almost certainly made by an AI agent."
fi
if [ "$POLICY" = ban ]; then
    message="$message
This project does not allow vibecoded contributions, so this PR has been closed."
fi
message="<!-- vibeguard-report -->
$message"

echo "vibeguard: this contribution is flagged as vibecoded"

if [ -n "${VIBEGUARD_REPORT:-}" ]; then
    printf '%s\n' "$message" >"$VIBEGUARD_REPORT"
    tab=$(printf '\t')
    {
        printf '"'
        printf '%s\n' "$message" |
            sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e "s/$tab/\\\\t/g" |
            awk '{ printf "%s%s", (NR > 1 ? "\\n" : ""), $0 }'
        printf '"\n'
    } >"$VIBEGUARD_REPORT.json"
fi

[ "$POLICY" = ban ] && exit 1
exit 0
