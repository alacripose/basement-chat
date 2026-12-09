#!/bin/sh
# Idle -> one real call -> after, on the probe instance at 8446 (same binary and key, its own data dir, so no
# orphan row hides the idle state). Each page boot reads the state line.
set -u
DB=/srv/basement-chat/probes/data-8446/chat.db
S=/srv/basement-chat
cd "$S" || exit 1
boot() {
  probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt "$1" render https://127.0.0.1:8446/ >/dev/null 2>&1
  echo "$1 exit=$?"
  sed -n '5,9p' "$1"
}
boot probes/ap-fb-bc-003/state-idle-8446.json
probes/2026-12-09-turn-on.sh 8446 "Use the sh tool once. Run this exact command: sleep 8. Write one short sentence before the call that begins with [Thoughtful]." | tail -2
for i in $(seq 1 40); do
  s=$(/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select state from turns order by created_at desc limit 1;")
  [ "$s" = "running" ] && break
  sleep 1
done
echo "state=$s"
for i in $(seq 1 40); do
  p=$(/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select phase from turns order by created_at desc limit 1;")
  [ "$p" = "tool" ] && break
  sleep 1
done
echo "phase=$p"
/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select id,state,phase,updated_at from turns order by created_at desc limit 1;"
date -u
boot probes/ap-fb-bc-003/state-mid-8446.json
for i in $(seq 1 90); do
  s=$(/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select state from turns order by created_at desc limit 1;")
  [ "$s" != "running" ] && break
  sleep 1
done
echo "after_state=$s"
/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select id,state,phase,updated_at from turns order by created_at desc limit 1;"
date -u
boot probes/ap-fb-bc-003/state-after-8446.json
