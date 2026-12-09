#!/bin/sh
# Run the restart-with-orphan case against the before binary and the installed binary, and print the real exit
# codes from inside this script (an exit code read through ssh is not reliable).
set -u
cd /srv/basement-chat || exit 1
BASEMENT_BINARY=/srv/basement-chat/probes/basement-chat-posix-before-recovery \
  probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt \
  probes/ap-fb-bc-003/recovery-old.json recovery > probes/recovery-old.log 2>&1
echo "old_exit=$?"
probes/2026-12-08-ap-fb-bc-003-browser-chromium.sh probes/prompt-audio.txt \
  probes/ap-fb-bc-003/recovery-new.json recovery > probes/recovery-new.log 2>&1
echo "new_exit=$?"
