#!/bin/sh
# The Debian harness reaches the owner's Windows machine through a reverse tunnel: this script runs
# inside the desktop's WSL as root and forwards this WSL's own sshd (port 2222) back to the Debian
# host's loopback. From there the harness's `desktop` tool has the drives at /mnt/c, /mnt/d, /mnt/f
# and Windows programs through cmd.exe / powershell.exe.
#
# Usage, inside WSL as root:  sh desktop-bridge.sh <debian-host>
# It is idempotent: a tunnel that is already up is left alone.
set -eu
HOST=${1:?usage: desktop-bridge.sh <debian-host>}

if pgrep -f "ssh -f -N" >/dev/null 2>&1; then
    echo "tunnel already up"
    exit 0
fi

/usr/sbin/sshd 2>/dev/null || true
nohup ssh -f -N -o BatchMode=yes -o ExitOnForwardFailure=yes -o StrictHostKeyChecking=accept-new \
    -o UserKnownHostsFile=/dev/null -o ServerAliveInterval=30 \
    -R 2222:127.0.0.1:2222 -i /root/m0/id_ed25519 "root@$HOST" >/root/tunnel.log 2>&1
sleep 1
if pgrep -f "ssh -f -N" >/dev/null 2>&1; then
    echo "tunnel up: $HOST loopback 2222 -> this WSL"
else
    echo "tunnel failed"
    cat /root/tunnel.log 2>/dev/null
    exit 1
fi
