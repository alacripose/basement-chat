#!/bin/sh
# Proves the bridge heals itself. Run from the office checkout on the desktop:
#   sh projects/basement-chat/deploy/bridge-heal-test.sh
# It kills the tunnel client and the WSL sshd, then polls the Debian loobpack forward until the
# harness's own path answers, printing the seconds it took. Nothing is typed between the kill and
# the recovery; the scheduled task and the WSL supervisor do the work.
set -u
HOST=$(tr -d '\r\n' </f/Documents/popit-shell/runlogs/toast/debian-host.txt)
KEY=/root/m0/id_ed25519
export MSYS2_ARG_CONV_EXCL='*'

echo "kill at $(date -u +%H:%M:%SZ)"
wsl.exe -d Debian -u root -- bash -lc "pkill -x ssh; pkill -x sshd; sleep 1; echo killed; ss -ltn | grep -c ':2222 '"
start=$(date +%s)
i=1
while [ "$i" -le 60 ]; do
    answer=$(wsl.exe -d Debian -u root -- ssh -o BatchMode=yes -o ConnectTimeout=4 -i "$KEY" "root@$HOST" \
        "ssh -q -p 2222 -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=2 -i /root/.ssh/desktop_ed25519 root@127.0.0.1 hostname" 2>/dev/null | tr -d '\r\n')
    if [ -n "$answer" ]; then
        echo "recovered in $(( $(date +%s) - start ))s at $(date -u +%H:%M:%SZ): $answer"
        exit 0
    fi
    i=$((i + 1))
    sleep 1
done
echo "not recovered after 60s"
exit 1
