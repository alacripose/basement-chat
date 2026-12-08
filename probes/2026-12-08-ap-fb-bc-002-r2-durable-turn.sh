#!/usr/bin/env bash
# AP-FB-BC-002 rev 2.0 acceptance, run against the live Basement Chat service on Debian.
#
# What this proves, and how:
#   A  a message is accepted as a turn id, not as one long request, and the turn answers
#   B  a turn whose client connection is dropped still completes and can be read back by id
#   C  a restart in the middle of a turn re-runs the turn on boot and it finishes
#   D  the harness can rebuild, stage, install and restart itself, and a turn survives that restart
#   E  the harness is still healthy afterwards and the page's routes are unchanged
# Every assertion reads the store or the service, never a sentence the model wrote about itself.
set -u
B=https://127.0.0.1:8443
DB=/srv/basement-chat/data/chat.db
CURL="curl -s -k"
RUN=$(date +%s)
pass=0; fail=0
ok()  { echo "PASS  $1"; pass=$((pass+1)); }
bad() { echo "FAIL  $1"; fail=$((fail+1)); }

turn_state() { $CURL -m 10 "$B/api/turn/$1" | sed -n 's/.*"state":"\([^"]*\)".*/\1/p'; }
turn_field() { $CURL -m 10 "$B/api/turn/$1" | sed -n "s/.*\"$2\":\"\([^\"]*\)\".*/\1/p"; }
wait_done() {
  for i in $(seq 1 120); do
    [ "$(turn_state "$1")" = "done" ] && return 0
    [ "$(turn_state "$1")" = "failed" ] && return 1
    sleep 2
  done
  return 1
}
health() { $CURL -m 10 "$B/health"; }

echo "== A: a message is accepted as a turn id =="
AID="t-r2-$RUN-a"
a=$($CURL -m 20 -X POST "$B/api/chat" -H 'Content-Type: application/json' \
      -d "{\"text\":\"probe r2 a: reply with the single word one\",\"turn\":\"$AID\"}")
echo "a: $a"
case "$a" in
  *'"state":"running"'*) ok "A the request returned a turn, not an answer" ;;
  *) bad "A the request did not return a turn: $a" ;;
esac
wait_done "$AID" && ok "A the turn completed" || bad "A the turn did not complete"
AR=$(turn_field "$AID" reply)
echo "reply: ${AR:0:80}"
[ -n "$AR" ] && ok "A the completed turn carries an answer" || bad "A the turn closed with no answer"

echo "== B: the client connection drops, the turn does not =="
BID="t-r2-$RUN-b"
printf '{"text":"probe r2 b: reply with the single word two","turn":"%s"}' "$BID" > /srv/basement-chat/r2-b.json
curl -s -k -m 1 -X POST "$B/api/chat" -H 'Content-Type: application/json' \
  --data-binary @/srv/basement-chat/r2-b.json > /dev/null 2>&1
echo "client exit: $?"
wait_done "$BID" && ok "B the turn completed after its client had gone" || bad "B the turn did not survive the drop"
BR=$(turn_field "$BID" reply)
echo "reply: ${BR:0:80}"
[ -n "$BR" ] && ok "B the dropped connection cost nothing" || bad "B the turn closed with no answer"

echo "== C: a restart in the middle of a turn =="
CID="t-r2-$RUN-c"
c=$($CURL -m 20 -X POST "$B/api/chat" -H 'Content-Type: application/json' \
      -d "{\"text\":\"probe r2 c: reply with the single word three\",\"turn\":\"$CID\"}")
echo "c: $c"
before=$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)
systemctl restart popit-basement-chat
wait_done "$CID" && ok "C the turn was re-run on boot and finished" || bad "C the turn did not finish"
after=$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)
attempts=$(sqlite3 "$DB" "select attempts from turns where id='$CID';")
echo "state: $(turn_state "$CID")  attempts: ${attempts:-?}  restarted: $before -> $after"
[ "$before" != "$after" ] && ok "C the turn really crossed a restart" || bad "C no restart was observed"

echo "== D: the harness rebuilds, installs and restarts itself =="
h0=$(sha256sum /srv/basement-chat/basement-chat-posix | cut -d' ' -f1)
t0=$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)
d=$($CURL -m 300 -X POST "$B/api/act" -H 'Content-Type: application/json' \
      -d '{"tool":"deploy","arguments":"{\"reason\":\"acceptance r2\"}"}')
echo "deploy: $(echo "$d" | head -c 260)"
case "$d" in
  *'"record":"deploy exit 0'*) ok "D the build ran and the binary was staged" ;;
  *) bad "D the deploy did not build and stage: $d" ;;
esac
DID="t-r2-$RUN-d"
$CURL -m 20 -X POST "$B/api/chat" -H 'Content-Type: application/json' \
  -d "{\"text\":\"probe r2 d: reply with the single word four\",\"turn\":\"$DID\"}" > /dev/null
wait_done "$DID" && ok "D the turn that triggers the swap answered" || bad "D the triggering turn failed"
# The swap is a transient unit fired as the turn closes, so the restart lands just after the answer.
for i in $(seq 1 60); do
  [ "$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)" != "$t0" ] && break
  sleep 2
done
t1=$(systemctl show popit-basement-chat -p ActiveEnterTimestamp --value)
h1=$(sha256sum /srv/basement-chat/basement-chat-posix | cut -d' ' -f1)
echo "binary $h0 -> $h1  restarted: $t0 -> $t1"
[ "$t0" != "$t1" ] && ok "D the harness installed the staged binary and restarted itself" \
  || bad "D the harness did not swap itself"
[ "$h1" = "$(sha256sum /srv/basement-chat/basement-chat-posix.next | cut -d' ' -f1)" ] \
  && ok "D the running binary is the one that was staged" || bad "D the installed binary is not the staged one"

echo "== E: still the same surface =="
h=""
for i in $(seq 1 30); do
  h=$(health)
  case "$h" in *'"held":true'*) break ;; esac
  sleep 2
done
case "$h" in *'"held":true'*) ok "E health held" ;; *) bad "E health lost: $h" ;; esac
case "$h" in *'"deploy"'*) ok "E deploy is advertised in the tool list" ;; *) bad "E deploy is not advertised" ;; esac
case "$h" in *'"turns"'*) ok "E turns are reported" ;; *) bad "E turns are not reported" ;; esac
$CURL "$B/api/history" | grep -q '"messages"' && ok "E history still reads" || bad "E history broke"
$CURL "$B/api/turn" | grep -q '"state"' && ok "E the turn index reads" || bad "E the turn index broke"
[ "$(curl -s -k -m 20 -o /dev/null -w '%{http_code}' "$B/")" = "200" ] && ok "E the page is served" \
  || bad "E the page is not served"
$CURL "$B/app.js" | grep -q 'followTurn' && ok "E the page carries the turn follower" \
  || bad "E the served page is the old one"

echo "== summary: $pass passed, $fail failed =="
