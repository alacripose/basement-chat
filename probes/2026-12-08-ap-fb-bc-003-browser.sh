#!/bin/sh
# Launch the host's own Firefox (Gecko) headless with Marionette, then run the browser proof against the served
# shell. The profile and the log live inside the Basement Chat project on this host, never in /tmp.
#
# Usage: ./2026-12-08-ap-fb-bc-003-browser.sh <prompt-file> <out-json> [url]
set -u
PROMPT=$(cat "$1")
OUT=$2
URL=${3:-https://127.0.0.1:8443/}
PROFILE=/srv/basement-chat/probes/browser-profile
mkdir -p "$PROFILE"
printf '%s\n' \
    'user_pref("marionette.port", 2828);' \
    'user_pref("marionette.enabled", true);' \
    'user_pref("media.autoplay.default", 0);' \
    'user_pref("media.autoplay.blocking_policy", 0);' \
    'user_pref("media.autoplay.block-webaudio", false);' \
    'user_pref("media.cubeb.backend", "null");' \
    'user_pref("browser.shell.checkDefaultBrowser", false);' \
    'user_pref("datareporting.policy.dataSubmissionEnabled", false);' \
    'user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);' \
    'user_pref("browser.startup.homepage_override.mstone", "ignore");' \
    'user_pref("network.captive-portal-service.enabled", false);' \
    > "$PROFILE/user.js"
rm -rf "$PROFILE/lock" "$PROFILE/.parentlock" 2>/dev/null
# The served certificate is CA:TRUE and is used as the server certificate. Firefox refuses that as an
# end-entity certificate and acceptInsecureCerts does not bypass it, so the same certificate is trusted as a
# CA in this test profile only (measured 2026-12-08: "insecure certificate").
if command -v certutil >/dev/null 2>&1; then
    certutil -A -n basement-chat -t "CT,," -i /srv/basement-chat/data/basement-chat-cert.pem -d "sql:$PROFILE" \
        >> /srv/basement-chat/probes/browser-firefox.log 2>&1
fi
MOZ_HEADLESS=1 firefox --headless --marionette --profile "$PROFILE" about:blank \
    > /srv/basement-chat/probes/browser-firefox.log 2>&1 &
FFPID=$!
sleep 4
node /srv/basement-chat/probes/2026-12-08-ap-fb-bc-003-browser.mjs "$URL" "$PROMPT" "$OUT" 2828
RC=$?
kill "$FFPID" 2>/dev/null
wait "$FFPID" 2>/dev/null
exit $RC
