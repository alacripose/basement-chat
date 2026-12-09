#!/bin/sh
# Reproduce the state-line fault on a real turn: read the label while the row is fresh, then at 190 s into one
# real 300 s tool call, with the raw turn row and event row beside it.
set -u
W='MSYS2_ARG_CONV_EXCL=*'
OUT=/mnt/f/Documents/systems_orchestration_manager/reports/fwca-001-a

echo "== 01:15 label while the first real call is open =="
MSYS2_ARG_CONV_EXCL='*' wsl.exe -d Debian -u root -- bash -lc 'ssh -o BatchMode=yes -i /root/m0/id_ed25519 root@192.168.0.15 "cat /srv/basement-chat/probes/ap-fb-bc-003/state-during.json"' | head -12

echo "== wait for the first turn to finish =="
sleep 45

echo "== post one real 300 s call =="
MSYS2_ARG_CONV_EXCL='*' wsl.exe -d Debian -u root -- bash -lc 'scp -q -o BatchMode=yes -i /root/m0/id_ed25519 /mnt/f/Documents/systems_orchestration_manager/projects/basement-chat/probes/2026-12-09-post-slow300.sh root@192.168.0.15:/srv/basement-chat/probes/ && ssh -o BatchMode=yes -i /root/m0/id_ed25519 root@192.168.0.15 "chmod +x /srv/basement_chat/probes/2026-12-09-post-slow300.sh 2>/dev/null; chmod +x /srv/basement-chat/probes/2026-12-09-post-slow300.sh && /srv/basement-chat/probes/2026-12-09-post-slow300.sh"' | tail -3

sleep 190
echo "== 190 s into the call: row and event =="
MSYS2_ARG_CONV_EXCL='*' wsl.exe -d Debian -u root -- ssh -o BatchMode=yes -i /root/m0/id_ed25519 root@192.168.0.15 '/usr/bin/sqlite3 -list /srv/basement-chat/data/chat.db "select id,state,phase,created_at,updated_at from turns order by rowid desc limit 1;"; /usr/bin/sqlite3 -list /srv/basement-chat/data/chat.db "select seq,status,tool,at,updated_at from events order by seq desc limit 1;"; date -u' 2>&1 | tail -4

echo "== page label at that moment =="
MSYS2_ARG_CONV_EXCL='*' wsl.exe -d Debian -u root -- bash -lc 'ssh -o BatchMode=yes -i /root/m0/id_ed25519 root@192.168.0.15 "cd /srv/basement-chat && rm -f probes/ap-fb-bc-003/state-190.json && setsid nohup probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt probes/ap-fb-bc-003/state-190.json render > probes/state-190.log 2>&1 < /dev/null & sleep 2; echo STARTED"'
sleep 22
MSYS2_ARG_CONV_EXCL='*' wsl.exe -d Debian -u root -- ssh -o BatchMode=yes -i /root/m0/id_ed25519 root@192.168.0.15 'sed -n "1,14p" /srv/basement-chat/probes/ap-fb-bc-003/state-190.json' 2>&1 | tail -14
