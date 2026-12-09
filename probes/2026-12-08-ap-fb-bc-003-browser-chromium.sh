#!/bin/sh
# Launch the host's Chromium headless with CDP, then run one browser proof mode against the served shell.
# Everything (profile, log, evidence) lives inside the Basement Chat project on this host.
#
# Usage: ./2026-12-08-ap-fb-bc-003-browser-chromium.sh <prompt-file> <out-json> <mode> [url]
# Modes: five | audio | pwa | state | recovery | full. blocked is audio's first half (no gesture).
set -u
PROMPT=$(cat "$1")
OUT=$2
MODE=${3:-full}
URL=${4:-https://127.0.0.1:8443/}
# A fresh profile per mode: the sound preference lives in localStorage, so a stale "off" from an earlier run
# would make a blocked-audio test report "off" instead (measured 2026-12-08).
PROFILE=/srv/basement-chat/probes/chrome-profile-$MODE
rm -rf "$PROFILE"
mkdir -p "$PROFILE"
# Headless Chromium allows autoplay by default, so the no-gesture run asks for the policy a normal window uses:
# no AudioContext before a user activation. "blocked" then means this browser refused to start the tone.
AUTOPLAY=--autoplay-policy=no-user-gesture-required
if [ "$MODE" = "audio" ]; then AUTOPLAY=--autoplay-policy=document-user-activation-required; fi
/usr/bin/chromium --headless=new --no-sandbox --disable-gpu --disable-dev-shm-usage \
    --remote-debugging-port=9222 --user-data-dir="$PROFILE" \
    --ignore-certificate-errors $AUTOPLAY \
    --no-first-run --no-default-browser-check about:blank \
    > /srv/basement-chat/probes/chromium.log 2>&1 &
CPID=$!
sleep 2
node --experimental-websocket /srv/basement-chat/probes/2026-12-08-ap-fb-bc-003-browser-chromium.mjs \
    "$URL" "$PROMPT" "$OUT" "$MODE"
RC=$?
kill "$CPID" 2>/dev/null
wait "$CPID" 2>/dev/null
exit $RC
