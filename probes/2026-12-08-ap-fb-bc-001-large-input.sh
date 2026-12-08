#!/usr/bin/env bash
# AP-FB-BC-001 (rev 1.0) — large input, regression and DevKit pad/say operations.
# Runs on the Debian host against the live door; the DevKit calls go to the stream on 127.0.0.1:8742.
set -u
B="https://127.0.0.1:8443"

big() { dd if=/dev/zero bs=1024 count="$1" 2>/dev/null | tr '\0' 'a'; }

echo "== H: an 8.5 KB message =="
TEXT="$(big 8) Reply with exactly: big-ok"
echo "bytes=$(printf %s "$TEXT" | wc -c | tr -d ' ')"
curl -s -k -X POST "$B/api/chat" -H 'Content-Type: application/json' \
  -d "{\"text\":\"$TEXT\"}" | head -c 220
echo

echo "== H: a 200 KB message (no artificial ceiling; an external refusal is reported as one) =="
HUGE="$(dd if=/dev/zero bs=1024 count=200 2>/dev/null | tr '\0' 'b')"
echo "bytes=$(printf %s "$HUGE" | wc -c | tr -d ' ')"
curl -s -k -X POST "$B/api/chat" -H 'Content-Type: application/json' \
  -d "{\"text\":\"$HUGE reply with exactly: huge-ok\"}" | head -c 300
echo

echo "== M: regression after the change =="
echo -n "history rows: "
curl -s -k "$B/api/history" | grep -o '"role"' | wc -l | tr -d ' '
echo -n "act: "
curl -s -k -X POST "$B/api/act" -H 'Content-Type: application/json' \
  -d '{"tool":"sh","arguments":"{\"command\":\"hostname\"}"}' | head -c 120
echo
echo -n "document list: "
curl -s -k "$B/api/document" | head -c 160
echo
echo -n "assignments: "
curl -s -k "$B/api/assignment" | head -c 200
echo
echo -n "health assignments: "
curl -s -k "$B/health" | sed 's/.*"assignments"//'
echo

echo "== DevKit MCP: pad insert, pad read, say, transcript =="
exec 3<>/dev/tcp/127.0.0.1/8742 || { echo "BLOCKED: the DevKit stream is not reachable on 127.0.0.1:8742"; exit 1; }
printf '%s\n' '{"stream":true,"method":"pad","params":{"pad":"notepad","from":"freebuff","kind":"insert","offset":0,"text":"AP-FB-BC-001 capability restoration"}}' >&3
timeout 6 head -1 <&3
printf '%s\n' '{"stream":true,"method":"pad","params":{"pad":"notepad","from":"freebuff","kind":"read"}}' >&3
timeout 6 head -1 <&3
printf '%s\n' '{"stream":true,"method":"say","params":{"from":"freebuff","body":"AP-FB-BC-001: removing the 8000-byte ceiling and adding document ingestion"}}' >&3
timeout 6 head -1 <&3
printf '%s\n' '{"stream":true,"method":"transcript","params":{}}' >&3
timeout 6 head -1 <&3
exec 3<&-
