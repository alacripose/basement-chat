#!/bin/sh
# Rebuild, install, restart, and read the orphan row and the recovery log. Run on the Debian host as root.
set -u
cd /srv/basement-chat || exit 1
echo "== build $(date -u) =="
./build.sh
echo "build_exit=$?"
sha256sum bb.new
echo "== stop / install / start =="
systemctl stop popit-basement-chat
echo "stop_exit=$?"
cp -f bb.new basement-chat-posix
echo "cp_exit=$?"
sha256sum basement-chat-posix
systemctl start popit-basement-chat
echo "start_exit=$?"
sleep 3
systemctl is-active popit-basement-chat
echo "== row after restart =="
/usr/bin/sqlite3 -cmd ".timeout 5000" -list data/chat.db "select id,state,attempts,code,error,updated_at from turns where id='t-968d4c0a8ae9f101b9';"
echo "== recovery lines =="
grep "recovery:" data/service.log | tail -8
echo "== done $(date -u) =="
