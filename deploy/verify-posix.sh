#!/bin/sh
# The Debian-side verification: the same requests the Windows reference answered, against this instance.
# Kept as a file so no shell quoting decides what is tested.
set -u
cd /srv/basement-chat || exit 1
CERT=data/basement-chat-cert.pem

kill_port() {
    pid=$(ss -ltnp "sport = :$1" 2>/dev/null | grep -o 'pid=[0-9]*' | head -1 | cut -d= -f2)
    if [ -n "${pid:-}" ]; then kill "$pid" 2>/dev/null; sleep 0.5; fi
}
kill_port 8444
kill_port 8445

mkdir -p secret-empty secret-bad
printf 'invalid-key\n' > secret-bad/tokenrouter.key

echo "--- model-key-absent (empty secret dir, port 8444)"
nohup ./basement-chat-posix --host 127.0.0.1 --port 8444 --web web --data data --secret secret-empty \
    >data/probe-8444.log 2>&1 &
PID4=$!
sleep 1
curl -sS -m 8 --cacert "$CERT" -X POST -d '{"text":"hello"}' https://127.0.0.1:8444/api/chat
echo
kill "$PID4" 2>/dev/null

echo "--- tokenrouter-refused (bad key, port 8445)"
nohup ./basement-chat-posix --host 127.0.0.1 --port 8445 --web web --data data --secret secret-bad \
    >data/probe-8445.log 2>&1 &
PID5=$!
sleep 1
curl -sS -m 60 --cacert "$CERT" -X POST -d '{"text":"hello"}' https://127.0.0.1:8445/api/chat
echo
kill "$PID5" 2>/dev/null

echo "--- text-absent (port 8443, the service)"
curl -sS -m 8 --cacert "$CERT" -X POST -d '{}' https://127.0.0.1:8443/api/chat
echo

echo "--- conversation (port 8443, the running service)"
curl -sS -m 220 --cacert "$CERT" -X POST \
    -d '{"text":"Reply with the single word: debian"}' https://127.0.0.1:8443/api/chat
echo

echo "--- history tail"
curl -sS -m 8 --cacert "$CERT" https://127.0.0.1:8443/api/history | tail -c 260
echo

echo "--- clear-not-confirmed"
curl -sS -m 8 --cacert "$CERT" -X POST -d '{}' https://127.0.0.1:8443/api/clear
echo

echo "--- health after the turn"
curl -sS -m 8 --cacert "$CERT" https://127.0.0.1:8443/health
echo
