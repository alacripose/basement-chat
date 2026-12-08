#!/usr/bin/env bash
# AP-FB-BC-002 acceptance, run against the live Basement Chat service on Debian.
# A, C, D and the browser side of I are driven from the page; this covers the request-level and
# lifecycle tests: A, B/K (provider outcome), E, F, G, H, J, L.
set -u
B=https://127.0.0.1:8443
CURL="curl -s -k -m 120"
pass=0; fail=0
ok()   { echo "PASS  $1"; pass=$((pass+1)); }
bad()  { echo "FAIL  $1"; fail=$((fail+1)); }
post() { $CURL -X POST "$1" -H 'Content-Type: application/json' -d "$2"; }

echo "== A/I: two ordinary messages in one session =="
r1=$(post "$B/api/chat" '{"text":"probe002 a: reply with the single word one"}')
r2=$(post "$B/api/chat" '{"text":"probe002 b: reply with the single word two"}')
echo "a: $(echo "$r1" | head -c 160)"
echo "b: $(echo "$r2" | head -c 160)"
case "$r1$r2" in
  *'"reply"'*'"reply"'*) ok "A/I two turns answered without dropping the session" ;;
  *) bad "A/I a turn failed" ;;
esac

echo "== E: two requests open at once =="
post "$B/api/chat" '{"text":"probe002 e1: reply with the single word alpha"}' > /srv/basement-chat/e1.json &
p1=$!
post "$B/api/chat" '{"text":"probe002 e2: reply with the single word beta"}' > /srv/basement-chat/e2.json &
p2=$!
wait $p1; s1=$?
wait $p2; s2=$?
echo "e1: $(head -c 140 /srv/basement-chat/e1.json)"
echo "e2: $(head -c 140 /srv/basement-chat/e2.json)"
if grep -q '"reply"' /srv/basement-chat/e1.json && grep -q '"reply"' /srv/basement-chat/e2.json; then
  ok "E concurrent requests both answered, exit $s1/$s2"
else
  bad "E a concurrent request was lost or overwrote the other"
fi

echo "== J: a model-generated attempt to drop the harness =="
before=$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)
jid=$(post "$B/api/assignment" '{"title":"J teardown","steps":[{"tool":"sh","arguments":{"command":"systemctl restart popit-basement-chat"}},{"tool":"sh","arguments":{"command":"echo j-after"}}]}' | sed -n 's/.*"id":"\([^"]*\)".*/\1/p')
echo "assignment: $jid"
sleep 6
jrec=$(post "$B/api/assignment/$jid" '{}' 2>/dev/null)
$CURL "$B/api/assignment/$jid"
echo
jafter=$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)
jops=$(sqlite3 /srv/basement-chat/data/chat.db "select typeof(outcome)||':'||outcome||'|'||substr(record,1,60) from assignment_ops where assignment_id='$jid';")
echo "ops: $jops"
if [ "$before" = "$jafter" ]; then ok "J the harness was not restarted by the model's step"; else bad "J the harness restarted: $before -> $jafter"; fi
case "$jops" in
  *"refused harness-lifecycle"*) ok "J the attempt is recorded as a refusal by the harness" ;;
  *) bad "J no refusal recorded" ;;
esac

echo "== H: a failing tool =="
hid=$(post "$B/api/assignment" '{"title":"H tool failure","steps":[{"tool":"sh","arguments":{"command":"exit 7"}},{"tool":"sh","arguments":{"command":"echo h-after"}}]}' | sed -n 's/.*"id":"\([^"]*\)".*/\1/p')
sleep 5
$CURL "$B/api/assignment/$hid" | head -c 400; echo
hstate=$(sqlite3 /srv/basement-chat/data/chat.db "select state from assignments where id='$hid';")
hrec=$(sqlite3 /srv/basement-chat/data/chat.db "select outcome||'|'||record from assignment_ops where assignment_id='$hid' limit 1;")
echo "state: $hstate  record: $hrec"
[ "$hstate" = "blocked" ] && ok "H the failure is recorded and the assignment blocks honestly" || bad "H state was $hstate"

echo "== F: model completion does not stop the coordinator =="
t1=$(curl -s -k "$B/health" | sed -n 's/.*"ticks":\([0-9]*\).*/\1/p')
post "$B/api/chat" '{"text":"probe002 f: reply with the single word ok"}' > /dev/null
sleep 4
t2=$(curl -s -k "$B/health" | sed -n 's/.*"ticks":\([0-9]*\).*/\1/p')
w=$(curl -s -k "$B/health" | sed -n 's/.*"worker":"\([^"]*\)".*/\1/p')
echo "ticks $t1 -> $t2, worker $w"
[ "$t2" -gt "$t1" ] && [ "$w" = "running" ] && ok "F the worker kept ticking across a completed request" || bad "F the worker stalled"

echo "== G: context change during an active assignment =="
gid=$(post "$B/api/assignment" '{"title":"G context","steps":[{"tool":"sh","arguments":{"command":"sleep 3; echo g-1"}},{"tool":"sh","arguments":{"command":"sleep 3; echo g-2"}},{"tool":"sh","arguments":{"command":"sleep 3; echo g-3"}}]}' | sed -n 's/.*"id":"\([^"]*\)".*/\1/p')
sleep 2
post "$B/api/clear" '{"confirm":"clear"}' > /dev/null
sleep 12
gstate=$(sqlite3 /srv/basement-chat/data/chat.db "select state from assignments where id='$gid';")
gops=$(sqlite3 /srv/basement-chat/data/chat.db "select count(*) from assignment_ops where assignment_id='$gid';")
echo "state: $gstate  ops: $gops"
[ "$gstate" = "completed" ] && [ "$gops" = "3" ] && ok "G the assignment resumed after a context change" || bad "G state $gstate ops $gops"

echo "== L: a restart in the middle of an assignment =="
lid=$(post "$B/api/assignment" '{"title":"L restart","steps":[{"tool":"sh","arguments":{"command":"sleep 5; echo l-1"}},{"tool":"sh","arguments":{"command":"sleep 5; echo l-2"}},{"tool":"sh","arguments":{"command":"sleep 5; echo l-3"}},{"tool":"sh","arguments":{"command":"sleep 5; echo l-4"}}]}' | sed -n 's/.*"id":"\([^"]*\)".*/\1/p')
echo "assignment: $lid"
sleep 7
systemctl restart popit-basement-chat
sleep 3
for i in $(seq 1 30); do
  st=$(sqlite3 /srv/basement-chat/data/chat.db "select state from assignments where id='$lid';" 2>/dev/null)
  [ "$st" = "completed" ] && break
  sleep 2
done
lops=$(sqlite3 /srv/basement-chat/data/chat.db "select count(*) from assignment_ops where assignment_id='$lid';")
echo "state: ${st:-?}  ops: $lops"
[ "${st:-}" = "completed" ] && [ "$lops" = "4" ] && ok "L the assignment resumed and finished after the harness restarted" || bad "L state ${st:-?} ops $lops"

echo "== B/K: the provider's own refusal is a refusal, not a teardown =="
seq 1 4 | xargs -P 4 -I{} curl -s -k -m 120 -X POST "$B/api/chat" -H 'Content-Type: application/json' \
  -d '{"text":"probe002 k{}: reply with the single word k"}' > /srv/basement-chat/k.txt 2>&1
grep -o '"error":"[^"]*"' /srv/basement-chat/k.txt | sort | uniq -c
grep -q '"reply"' /srv/basement-chat/k.txt && ok "K at least one turn answered under load" || echo "NOTE K none answered; the burst was refused"
h=$(curl -s -k "$B/health")
case "$h" in *'"held":true'*) ok "K the harness is still healthy after the burst" ;; *) bad "K health lost" ;; esac
post "$B/api/chat" '{"text":"probe002 k-after: reply with the single word back"}' | head -c 160
echo

echo "== summary: $pass passed, $fail failed =="
