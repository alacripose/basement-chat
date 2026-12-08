#!/usr/bin/env bash
# AP-FB-BC-001 test H, the large half: a 200 KB message sent as a file body, so the shell's argument limit is
# not what is being measured. Whatever the provider answers is recorded as the answer; the point is that the
# harness itself no longer refuses the message.
set -u
printf '{"text":"' > /srv/basement-chat/data/incoming/huge.json
dd if=/dev/zero bs=1024 count=200 2>/dev/null | tr '\0' 'b' >> /srv/basement-chat/data/incoming/huge.json
printf ' reply with exactly: huge-ok"}' >> /srv/basement-chat/data/incoming/huge.json
echo "payload bytes: $(wc -c < /srv/basement-chat/data/incoming/huge.json)"
curl -s -k -X POST https://127.0.0.1:8443/api/chat -H 'Content-Type: application/json' \
  --data-binary @/srv/basement-chat/data/incoming/huge.json | head -c 400
echo
