#!/bin/sh
# Final live proof after the code-rotation restart. Runs on the Debian host as root.
# It restarts only to issue a fresh one-time desk code; the binary and the page are not touched.
set -u
B=https://127.0.0.1:8443
systemctl restart popit-basement-chat
sleep 3
PID=$(systemctl show -p MainPID --value popit-basement-chat)
echo "main_pid=$PID"
sha256sum "/proc/$PID/exe" /srv/basement-chat/basement-chat-posix
systemctl show -p ActiveEnterTimestamp -p ExecMainStartTimestamp -p User popit-basement-chat
curl -sk -o /dev/null -w 'page_http=%{http_code}\n' "$B/"
curl -sk "$B/index.pins.json" | sha256sum
curl -sk "$B/app.js" | sha256sum
echo "served_signin_card=$(curl -sk "$B/app.js" | grep -c deskSignIn || true)"
echo "served_sound=$(curl -sk "$B/" | grep -c 'id="sound"' || true)"
echo "served_clear=$(curl -sk "$B/" | grep -c 'id="clear"' || true)"
echo "no_session_http=$(curl -sk -o /dev/null -w '%{http_code}' -X POST "$B/api/chat" -H 'Content-Type: application/json' -d '{"text":"after restart"}')"
ls -l /srv/basement-chat/data/desk-code.txt
curl -sk "$B/health"
echo
