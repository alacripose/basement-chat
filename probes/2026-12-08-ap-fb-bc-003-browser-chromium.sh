#!/bin/sh
# Launch the host's Chromium headless with CDP, then run the browser proof against the served shell.
# Everything (profile, log, evidence) lives inside the Basement Chat project on this host.
#
# Usage: ./2026-12-08-ap-fb-bc-003-browser-chromium.sh <prompt-file> <out-json> [url]
set -u
PROMPT=$(cat "$1")
OUT=$2
URL=${3:-https://127.0.0.1:8443/}
PROFILE=/srv/basement-chat/probes/chrome-profile
mkdir -p "$PROFILE"
rm -rf "$PROFILE/SingletonLock" 2>/dev/null
/usr/bin/chromium --headless=new --no-sandbox --disable-gpu --disable-dev-shm-usage \
    --remote-debugging-port=9222 --user-data-dir="$PROFILE" \
    --ignore-certificate-errors --autoplay-policy=no-user-gesture-required \
    --no-first-run --no-default-browser-check about:blank \
    > /srv/basement-chat/probes/chromium.log 2>&1 &
CPID=$!
sleep 2
# This host's node is v20, where the browser-compatible WebSocket client is behind a flag.
node --experimental-websocket /srv/basement-chat/probes/2026-12-08-ap-fb-bc-003-browser-chromium.mjs "$URL" "$PROMPT" "$OUT"
RC=$?
kill "$CPID" 2>/dev/null
wait "$CPID" 2>/dev/null
exit $RC
