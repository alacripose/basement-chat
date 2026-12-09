#!/bin/sh
# Run the state check on the live page and print its real exit code from inside this script.
set -u
cd /srv/basement-chat || exit 1
probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt \
  probes/ap-fb-bc-003/state-check3.json state > probes/state-check3.log 2>&1
echo "state_exit=$?"
sed -n '5,30p' probes/ap-fb-bc-003/state-check3.json
