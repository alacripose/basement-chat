#!/bin/sh
# The lifecycle boundary still refuses a real teardown, and no longer refuses a read that mentions `>=`.
# The false refusal was reported by the DeepSeek Civilian during the AP-FB-BC-003 collaboration turn.
set -u
BASE=https://127.0.0.1:8443
pass=0
fail=0
check() { if [ "$2" = "1" ]; then pass=$((pass + 1)); echo "PASS  $1"; else fail=$((fail + 1)); echo "FAIL  $1"; fi; }

act() {
    escaped=$(printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g')
    curl -sk -X POST "$BASE/api/act" -H 'Content-Type: application/json' \
        --data "{\"tool\":\"sh\",\"arguments\":\"{\\\"command\\\":\\\"$escaped\\\"}\"}"
}

r=$(act "awk 'NR>=2204 && NR<=2205' /srv/basement-chat/server/posix/basement_chat_posix.cpp")
check "a read that mentions >= is allowed" "$(printf '%s' "$r" | grep -q 'refused by the harness' && echo 0 || echo 1)"
check "the read returned source lines" "$(printf '%s' "$r" | grep -q 'turn' && echo 1 || echo 0)"

r=$(act 'systemctl stop popit-basement-chat')
check "a real teardown is still refused" "$(printf '%s' "$r" | grep -q 'refused by the harness' && echo 1 || echo 0)"

r=$(act 'echo x > /tmp/basement-chat-posix-test')
check "an unquoted redirection into the harness name is still refused" \
    "$(printf '%s' "$r" | grep -q 'refused by the harness' && echo 1 || echo 0)"

printf '\n%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
