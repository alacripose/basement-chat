#!/bin/sh
# Makes N attempts at the configured model through the real upstream and prints the status and the
# first bytes of each answer. The key is read from the file the service reads; it is never printed.
# Usage: upstream-probe.sh [key-file] [attempts] [model]
set -u
KEY_FILE=${1:-/srv/basement-chat/secret/tokenrouter.key}
ATTEMPTS=${2:-4}
MODEL=${3:-deepseek/deepseek-v4.1-flash-1017-free}
KEY=$(cat "$KEY_FILE") || { echo "key-absent: $KEY_FILE"; exit 2; }
i=1
while [ "$i" -le "$ATTEMPTS" ]; do
  code=$(curl -s -o /tmp/upstream-answer.json -w '%{http_code}' https://api.tokenrouter.com/v1/chat/completions \
    -H "Authorization: Bearer $KEY" -H 'Content-Type: application/json' \
    --data '{"model":"'"$MODEL"'","messages":[{"role":"user","content":"Reply with the single word held."}],"max_tokens":20}')
  echo "attempt $i status $code $(head -c 200 /tmp/upstream-answer.json)"
  [ "$code" = "200" ] && exit 0
  sleep 3
  i=$((i + 1))
done
exit 1
