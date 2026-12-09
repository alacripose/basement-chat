#!/bin/sh
# Wait for the newest turn to enter its tool phase, then read the page's state line while that call is open.
DB=/srv/basement-chat/data/chat.db
for i in $(seq 1 60); do
  p=$(/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select phase from turns order by created_at desc limit 1;")
  [ "$p" = "tool" ] && break
  sleep 2
done
echo "phase=$p"
/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select id,state,phase,updated_at from turns order by created_at desc limit 1;"
/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select seq,status,tool,at from events order by seq desc limit 1;"
date -u
cd /srv/basement-chat || exit 1
probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt probes/ap-fb-bc-003/state-live3.json render > probes/state-live3.log 2>&1
echo "live_exit=$?"
sed -n '5,9p' probes/ap-fb-bc-003/state-live3.json
