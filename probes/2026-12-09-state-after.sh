#!/bin/sh
# After the real turn ends, read the state line on a new page.
DB=/srv/basement-chat/data/chat.db
for i in $(seq 1 90); do
  s=$(/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select state from turns order by created_at desc limit 1;")
  [ "$s" != "running" ] && break
  sleep 2
done
echo "state=$s"
/usr/bin/sqlite3 -cmd ".timeout 3000" -list "$DB" "select id,state,phase,updated_at,code from turns order by created_at desc limit 1;"
date -u
cd /srv/basement-chat || exit 1
probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt probes/ap-fb-bc-003/state-after.json render > probes/state-after.log 2>&1
echo "after_exit=$?"
sed -n '5,9p' probes/ap-fb-bc-003/state-after.json
