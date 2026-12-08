#!/bin/sh
# Runs inside the desktop's WSL as root. It is the thing that makes the link self-healing:
#   - sshd is started if it is not listening on 2222;
#   - the reverse tunnel is started, and re-started every time it exits, with keepalives so a
#     half-open connection is noticed in ~45 s rather than never.
# It never exits; the Windows scheduled task only has to make sure this loop is alive.
#
# Usage: desktop-bridge-supervisor.sh <debian-host>
set -u
HOST=${1:?usage: desktop-bridge-supervisor.sh <debian-host>}
LOG=/root/desktop-bridge.log
PIDFILE=/run/desktop-bridge-supervisor.pid

mkdir -p /run /run/sshd
echo $$ >"$PIDFILE"

say() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" >>"$LOG"; }

# Keep the log from growing without bound across restarts.
if [ -f "$LOG" ] && [ "$(wc -c <"$LOG")" -gt 200000 ]; then
    tail -c 50000 "$LOG" >"$LOG.tmp" && mv "$LOG.tmp" "$LOG"
fi

say "supervisor starting (pid $$) for $HOST"
# Only one supervisor may own the tunnel: two loops raced for the same remote port, and the loser
# logged an endless 'remote port forwarding failed' retry while the winner held the link.
exec 9>/run/desktop-bridge-supervisor.lock
if command -v flock >/dev/null 2>&1; then
    if ! flock -n 9; then
        say "another supervisor holds the lock; exiting"
        exit 0
    fi
fi

while :; do
    if ! ss -ltn 2>/dev/null | grep -q ':2222 '; then
        /usr/sbin/sshd 2>>"$LOG" && say "sshd started" || say "sshd failed to start"
    fi
    say "tunnel up attempt"
    ssh -N -o BatchMode=yes -o ExitOnForwardFailure=yes -o StrictHostKeyChecking=accept-new \
        -o UserKnownHostsFile=/dev/null -o ServerAliveInterval=15 -o ServerAliveCountMax=3 \
        -o ConnectTimeout=10 -R 2222:127.0.0.1:2222 -i /root/m0/id_ed25519 "root@$HOST" 2>>"$LOG"
    say "tunnel exited with $?, retrying in 5s"
    sleep 5
done
