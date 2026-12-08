#!/bin/sh
# Called by the Windows scheduled task (every minute). Idempotent: if the supervisor loop is already
# running it does nothing; if not, it starts it detached so it outlives the task process.
# Exit 0 means a supervisor is running, 1 means it could not be started.
# A pidfile is used rather than a pgrep pattern: the pattern matched the calling shell's own command
# line, so the check reported success while nothing had been started.
set -u
HOST=${1:?usage: desktop-bridge-ensure.sh <debian-host>}
PIDFILE=/run/desktop-bridge-supervisor.pid

if [ -f "$PIDFILE" ]; then
    PID=$(cat "$PIDFILE" 2>/dev/null || true)
    if [ -n "${PID:-}" ] && kill -0 "$PID" 2>/dev/null; then
        exit 0
    fi
fi

mkdir -p /run/sshd
/usr/sbin/sshd 2>/dev/null || true
setsid nohup /bin/sh /root/desktop-bridge-supervisor.sh "$HOST" >/dev/null 2>&1 &
NEW=$!
echo "$NEW" >"$PIDFILE"
sleep 1
if kill -0 "$NEW" 2>/dev/null; then
    exit 0
fi
echo "supervisor did not stay up; see /root/desktop-bridge.log" >&2
exit 1
