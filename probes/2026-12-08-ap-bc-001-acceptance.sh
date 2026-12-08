#!/usr/bin/env bash
# AP-BC-001 (rev 2.0) acceptance probe — tests A, B, C, D, E, F, G and R.
# Runs against the live service on the Debian host. Every result printed here comes from the harness's own
# records (GET /api/assignment/<id>), not from a promise about them. A test that cannot be run prints BLOCKED
# with the reason instead of a pass.
set -u
B="${B:-https://127.0.0.1:8443}"
CURL="curl -s -k"
PASS=0
FAIL=0
BLOCKED=0
OUT=""
pass() { PASS=$((PASS + 1)); echo "PASS  $1  $2"; }
fail() { FAIL=$((FAIL + 1)); echo "FAIL  $1  $2"; }
blocked() { BLOCKED=$((BLOCKED + 1)); echo "BLOCKED  $1  $2"; }

jget() { sed -n "s/.*\"$1\":\"\([^\"]*\)\".*/\1/p" | head -1; }
jnum() { sed -n "s/.*\"$1\":\([0-9][0-9]*\).*/\1/p" | head -1; }

create() {
  $CURL -X POST "$B/api/assignment" -H 'Content-Type: application/json' \
    -d "{\"title\":\"$1\",\"objective\":\"acceptance probe $1\",\"authority\":\"AP-BC-001 rev 2.0\",\"acceptance\":\"every step held\",\"steps\":$2}" | jget id
}
state_of() { $CURL "$B/api/assignment/$1" | jget state; }
ops_held() { $CURL "$B/api/assignment/$1" | grep -o '"outcome":"held"' | wc -l | tr -d ' '; }
ops_rows() { $CURL "$B/api/assignment/$1" | grep -o '"record":"' | wc -l | tr -d ' '; }
pending_steps() { $CURL "$B/api/assignment/$1" | grep -o '"state":"pending"' | wc -l | tr -d ' '; }
wait_for() {
  local id="$1" want="$2" limit="$3" i=0 s=""
  while [ "$i" -lt "$limit" ]; do
    s=$(state_of "$id")
    [ "$s" = "$want" ] && { echo "$s"; return 0; }
    sleep 1
    i=$((i + 1))
  done
  echo "$s"
}
steps() { # steps <n> <tag>
  local n="$1" tag="$2" body="" i=1
  while [ "$i" -le "$n" ]; do
    body="$body{\"tool\":\"sh\",\"arguments\":{\"command\":\"echo $tag-$i\"}},"
    i=$((i + 1))
  done
  echo "[${body%,}]"
}
ask() { $CURL -X POST "$B/api/chat" -H 'Content-Type: application/json' -d "{\"text\":\"$1\"}"; }

echo "== AP-BC-001 acceptance probe =="
curl -s -k "$B/health" | grep -q '"held":true' || { echo "BLOCKED all: /health did not answer held"; exit 1; }
echo "health: $(curl -s -k "$B/health" | sed 's/.*"assignments"//')"

# ---------------------------------------------------------------- F: continuous execution
id=$(create "F continuous" "$(steps 4 f)")
[ -n "$id" ] || { blocked F "assignment could not be created"; }
s=$(wait_for "$id" completed 45)
[ "$s" = "completed" ] && [ "$(ops_held "$id")" = "4" ] \
  && pass F "4 steps ran with no user message (id $id, ops $(ops_held "$id"))" \
  || fail F "state $s, held ops $(ops_held "$id") of 4"

# ---------------------------------------------------------------- A: conversation continuity
id=$(create "A conversation" "$(steps 6 a)")
r=$(ask "Answer with exactly: probe-a")
ans_len=$(printf '%s' "$r" | wc -c | tr -d ' ')
s=$(wait_for "$id" completed 60)
[ "$ans_len" -gt 20 ] && [ "$s" = "completed" ] && [ "$(ops_held "$id")" = "6" ] \
  && pass A "answered ($ans_len bytes) and the assignment still finished all 6 steps (id $id)" \
  || fail A "answer bytes $ans_len, state $s, held ops $(ops_held "$id") of 6"

# ---------------------------------------------------------------- B: multiple conversational turns
id=$(create "B turns" "$(steps 6 b)")
r1=$(ask "Status question: how many steps has the active assignment completed?")
r2=$(ask "Unrelated question: what is two plus two?")
s=$(wait_for "$id" completed 60)
[ "$(printf '%s%s' "$r1" "$r2" | wc -c)" -gt 40 ] && [ "$s" = "completed" ] && [ "$(ops_held "$id")" = "6" ] \
  && pass B "two turns answered, assignment finished without being restarted (id $id)" \
  || fail B "state $s, held ops $(ops_held "$id") of 6"

# ---------------------------------------------------------------- C: explicit cancellation
id=$(create "C cancel" "$(steps 8 c)")
sleep 4
before=$(ops_rows "$id")
$CURL -X POST "$B/api/assignment/$id/cancel" >/dev/null
sleep 6
after=$(ops_rows "$id")
s=$(state_of "$id")
pend=$(pending_steps "$id")
[ "$s" = "cancelled" ] && [ "$before" = "$after" ] && [ "$pend" -gt 0 ] \
  && pass C "cancelled with $after operations preserved and $pend steps left unrun (id $id)" \
  || fail C "state $s, ops before $before after $after, pending $pend"

# ---------------------------------------------------------------- D: context recovery
id=$(create "D context" "$(steps 6 d)")
sleep 3
$CURL -X POST "$B/api/clear" -H 'Content-Type: application/json' -d '{"confirm":"clear"}' >/dev/null
s=$(wait_for "$id" completed 60)
hist=$(curl -s -k "$B/api/history" | grep -o '"role"' | wc -l | tr -d ' ')
[ "$s" = "completed" ] && [ "$(ops_held "$id")" = "6" ] && [ "$hist" -lt 4 ] \
  && pass D "assignment finished after the conversation was cleared (history rows $hist, id $id)" \
  || fail D "state $s, held ops $(ops_held "$id"), history rows $hist"

# ---------------------------------------------------------------- R: user message non-disruption
id=$(create "R messages" "$(steps 6 r)")
sleep 3
ask "Interrupt with a question: which assignment is active right now?" >/dev/null
s=$(wait_for "$id" completed 60)
[ "$s" = "completed" ] && [ "$(ops_held "$id")" = "6" ] \
  && pass R "message mid-run did not reset the work lane (id $id, 6 held)" \
  || fail R "state $s, held ops $(ops_held "$id") of 6"
# after a tool failure the assignment blocks, and a message must not clear that block
id=$(create "R failure" '[{"tool":"sh","arguments":{"command":"echo ok"}},{"tool":"sh","arguments":{"command":"exit 4"}},{"tool":"sh","arguments":{"command":"echo after"}}]')
wait_for "$id" blocked 30 >/dev/null
s1=$(state_of "$id")
ask "A message after a failure: is the blocked assignment still blocked?" >/dev/null
s2=$(state_of "$id")
[ "$s1" = "blocked" ] && [ "$s2" = "blocked" ] \
  && pass R-failure "blocked assignment stays blocked across a user message (id $id)" \
  || fail R-failure "before '$s1' after '$s2'"

# ---------------------------------------------------------------- G: multiple assignments
g1=$(create "G one" "$(steps 3 g1)")
g2=$(create "G two" "$(steps 3 g2)")
s1=$(wait_for "$g1" completed 45)
s2=$(wait_for "$g2" completed 45)
[ "$s1" = "completed" ] && [ "$s2" = "completed" ] && [ "$(ops_held "$g1")" = "3" ] && [ "$(ops_held "$g2")" = "3" ] \
  && pass G "two assignments finished with separate states ($g1, $g2)" \
  || fail G "states $s1/$s2 held $(ops_held "$g1")/$(ops_held "$g2")"

# ---------------------------------------------------------------- E: runtime recovery
id=$(create "E restart" "$(steps 10 e)")
sleep 4
before=$(ops_rows "$id")
systemctl kill -s KILL popit-basement-chat
sleep 1
systemctl start popit-basement-chat
sleep 3
after_boot=$(state_of "$id")
s=$(wait_for "$id" completed 90)
total=$(ops_rows "$id")
[ "$before" -ge 1 ] && [ "$s" = "completed" ] && [ "$total" -ge 10 ] \
  && pass E "killed with $before operations done, restarted, finished with $total operations (id $id)" \
  || fail E "before kill $before, state after restart '$after_boot' then '$s', operations $total"

echo "== total: PASS $PASS, FAIL $FAIL, BLOCKED $BLOCKED =="
[ "$FAIL" -eq 0 ] && [ "$BLOCKED" -eq 0 ]
