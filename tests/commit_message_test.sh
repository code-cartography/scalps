#!/bin/sh

set -eu

fail() {
    echo "commit message test failed: $1" >&2
    exit 1
}

if [ "$#" -ne 1 ]; then
    fail "usage: commit_message_test.sh COMMIT_HELPER"
fi

commit_helper=$1
test_directory=$(mktemp -d "${TMPDIR:-/tmp}/scalps-commit-test.XXXXXX")
trap 'rm -f "$test_directory/error" "$test_directory/output"; rmdir "$test_directory"' EXIT HUP INT TERM

subject="Construct validated commit messages"
first_paragraph="Wrap each prose paragraph at word boundaries before the repository hook validates the complete commit message, avoiding repeated commit attempts caused by lines that only look short enough."
second_paragraph="Keep separate arguments as separate paragraphs."
message=$("$commit_helper" --print "$subject" "$first_paragraph" "$second_paragraph")

actual_subject=$(printf '%s\n' "$message" | awk 'NR == 1 { print }')
[ "$actual_subject" = "$subject" ] || fail "subject changed"

printf '%s\n' "$message" |
    awk '
        length($0) > 72 {
            exit 1
        }
    ' || fail "generated message contains an overlong line"

body_line_count=$(
    printf '%s\n' "$message" |
        awk 'NR > 2 && NF != 0 { count += 1 } END { print count + 0 }'
)
[ "$body_line_count" -ge 3 ] || fail "long prose was not wrapped"

printf '%s\n' "$message" |
    awk 'NR > 2 && NF == 0 { found = 1 } END { exit !found }' ||
    fail "body paragraphs were not separated"

long_subject=$(awk 'BEGIN { for (count = 0; count < 73; ++count) printf "s" }')
if "$commit_helper" --print "$long_subject" >"$test_directory/output" 2>"$test_directory/error"; then
    fail "overlong subject was accepted"
fi
grep -q "line 1 exceeds 72 characters (73)" "$test_directory/error" ||
    fail "overlong subject diagnostic was not reported by the hook"

long_word=$(awk 'BEGIN { for (count = 0; count < 73; ++count) printf "w" }')
if "$commit_helper" --print "Reject an overlong body word" "$long_word" >"$test_directory/output" 2>"$test_directory/error"; then
    fail "overlong body word was accepted"
fi
grep -q "line 3 exceeds 72 characters (73)" "$test_directory/error" ||
    fail "overlong body diagnostic was not reported by the hook"

if "$commit_helper" --print >"$test_directory/output" 2>"$test_directory/error"; then
    fail "missing subject was accepted"
fi
grep -q "^usage: tools/commit" "$test_directory/error" ||
    fail "missing subject did not show usage"
