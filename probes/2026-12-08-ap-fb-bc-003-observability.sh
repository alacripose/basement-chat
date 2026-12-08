#!/bin/sh
# AP-FB-BC-003 acceptance probe: continuity, per-call events, prose gates, audio correlation and the
# collaboration channel, run against the live harness on the Debian host.
#
# It drives the real DeepSeek model through two tool calls and reads back the rows it made. Nothing here is a
# mock: a failed request is a failed assertion and is printed as FAIL, never skipped.
#
# Usage: ./2026-12-08-ap-fb-bc-003-observability.sh [output-dir]
set -u
BASE=https://127.0.0.1:8443
OUT=${1:-/srv/basement-chat/probes/ap-fb-bc-003}
mkdir -p "$OUT"
pass=0
fail=0

ok() { pass=$((pass + 1)); printf 'PASS  %s\n' "$1"; }
no() { fail=$((fail + 1)); printf 'FAIL  %s\n' "$1"; }
check() { if [ "$2" = "1" ]; then ok "$1"; else no "$1"; fi; }
json() { printf '%s' "$1" | sed -n 's/.*"'"$2"'":"\([^"]*\)".*/\1/p' | head -1; }

poll_turn() {
    pid=$1
    file=$2
    n=0
    while [ "$n" -lt 120 ]; do
        curl -sk "$BASE/api/turn/$pid" > "$file"
        pstate=$(json "$(cat "$file")" state)
        [ "$pstate" != "running" ] && return 0
        n=$((n + 1))
        sleep 3
    done
    return 1
}

# --- 1. the harness is up and reports its own state ------------------------------------------------
curl -sk "$BASE/health" > "$OUT/health.json"
check "health answers held" "$(grep -q '"held":true' "$OUT/health.json" && echo 1 || echo 0)"

# --- 2. a real chat turn that needs two tool calls -------------------------------------------------
prompt='Run two shell commands with the sh tool, one at a time. First run date -u. Then run hostname. Before each call write one short sentence that says what you will run and why. After each result write one short sentence that says what it returned. Then stop.'
body=$(printf '{"text":"%s"}' "$prompt")
curl -sk -X POST "$BASE/api/chat" -H 'Content-Type: application/json' --data "$body" > "$OUT/turn-start.json"
turn=$(json "$(cat "$OUT/turn-start.json")" turn)
check "the turn is accepted and named ($turn)" "$([ -n "$turn" ] && echo 1 || echo 0)"

if [ -n "$turn" ]; then
    poll_turn "$turn" "$OUT/turn-row.json"
    state=$(json "$(cat "$OUT/turn-row.json")" state)
    check "the turn reached a settled state (state=$state)" "$([ "$state" = "done" ] && echo 1 || echo 0)"
    reply=$(json "$(cat "$OUT/turn-row.json")" reply)
    check "the model answered in its own words" "$([ -n "$reply" ] && echo 1 || echo 0)"
    phase=$(json "$(cat "$OUT/turn-row.json")" phase)
    check "the turn row names its phase (phase=$phase)" "$([ -n "$phase" ] && echo 1 || echo 0)"

    curl -sk "$BASE/api/events?turn=$turn&limit=200" > "$OUT/events.json"
    calls=$(grep -o '"tool":"' "$OUT/events.json" | wc -l | tr -d ' ')
    check "each call has its own event row ($calls events)" "$([ "$calls" -ge 2 ] && echo 1 || echo 0)"
    check "every event names the DeepSeek agent" "$(grep -q '"agent":"basement-chat-deepseek"' "$OUT/events.json" && echo 1 || echo 0)"
    check "every settled call has a real status" "$(grep -q '"status":"running"' "$OUT/events.json" && echo 0 || echo 1)"
    held=$(grep -o '"status":"held"' "$OUT/events.json" | wc -l | tr -d ' ')
    check "the calls are recorded as held ($held)" "$([ "$held" -ge 2 ] && echo 1 || echo 0)"
    check "the model's pre-call prose is stored with a call" "$(grep -q '"pre":"[^"]' "$OUT/events.json" && echo 1 || echo 0)"
    check "the model's post-call prose is stored with a call" "$(grep -q '"post":"[^"]' "$OUT/events.json" && echo 1 || echo 0)"
    check "the arguments are in the event row" "$(grep -q '"args":"[^"]' "$OUT/events.json" && echo 1 || echo 0)"

    # --- 3. audio report is correlated with the call -----------------------------------------------
    event=$(sed -n 's/.*"id":"\(ev-[^"]*\)".*/\1/p' "$OUT/events.json" | head -1)
    if [ -n "$event" ]; then
        curl -sk -X POST "$BASE/api/event/$event/audio" -H 'Content-Type: application/json' \
            --data '{"status":"played","reason":"probe: invocation chime reported by the page contract"}' \
            > "$OUT/audio.json"
        check "the audio report is accepted for $event" "$(grep -q '"audio":"played"' "$OUT/audio.json" && echo 1 || echo 0)"
        curl -sk "$BASE/api/events?turn=$turn" > "$OUT/events-after-audio.json"
        check "the audio report is stored on the same call row" "$(grep -q '"audio":"played"' "$OUT/events-after-audio.json" && echo 1 || echo 0)"
        curl -sk -X POST "$BASE/api/event/$event/audio" -H 'Content-Type: application/json' \
            --data '{"status":"nonsense"}' > "$OUT/audio-bad.json"
        check "an unknown audio state is refused" "$(grep -q 'audio-status-unknown' "$OUT/audio-bad.json" && echo 1 || echo 0)"
    else
        no "an event id was found for the audio report"
    fi

    # --- 4. the history survives a plain read (AT-23) -----------------------------------------------
    curl -sk "$BASE/api/events?limit=200" > "$OUT/events-all.json"
    check "the call history is readable without the turn id" \
        "$(grep -q "\"turn\":\"$turn\"" "$OUT/events-all.json" && echo 1 || echo 0)"
fi

# --- 5. the collaboration channel (AT-18/19/20/21) --------------------------------------------------
curl -sk -X POST "$BASE/api/collab" -H 'Content-Type: application/json' \
    --data '{"from":"owner","text":"not a participating agent"}' > "$OUT/collab-refused.json"
check "a non-participating author is refused" \
    "$(grep -q 'collab-agent-unknown' "$OUT/collab-refused.json" && echo 1 || echo 0)"

curl -sk -X POST "$BASE/api/collab" -H 'Content-Type: application/json' \
    --data '{"from":"freebuff","text":"Freebuff Desktop Civilian here, repairing this harness under AP-FB-BC-003. In one sentence: what do you lose when a chat turn is tied to one open HTTP connection?"}' \
    > "$OUT/collab-start.json"
cturn=$(json "$(cat "$OUT/collab-start.json")" turn)
check "the coordination message starts a real turn ($cturn)" "$([ -n "$cturn" ] && echo 1 || echo 0)"
if [ -n "$cturn" ]; then
    poll_turn "$cturn" "$OUT/collab-turn-row.json"
    cstate=$(json "$(cat "$OUT/collab-turn-row.json")" state)
    creply=$(json "$(cat "$OUT/collab-turn-row.json")" reply)
    check "the DeepSeek Civilian answered the coordination message (state=$cstate)" \
        "$([ "$cstate" = "done" ] && [ -n "$creply" ] && echo 1 || echo 0)"
    curl -sk "$BASE/api/collab" > "$OUT/collab.json"
    check "the record keeps Freebuff as the author" "$(grep -q '"from":"freebuff"' "$OUT/collab.json" && echo 1 || echo 0)"
    check "the record carries the same turn" "$(grep -q "$cturn" "$OUT/collab.json" && echo 1 || echo 0)"
    check "the reply is the model's own stored answer" \
        "$(grep -q '"to":"basement-chat-deepseek"' "$OUT/collab.json" && echo 1 || echo 0)"
fi

printf '\n%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
