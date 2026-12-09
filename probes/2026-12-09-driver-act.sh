#!/bin/sh
# Carry one JSON payload to the Debian machine and run it through the signed driver surface.
# The act runs as popit-call's own user; the payload file is the exact bytes the driver receives,
# so no shell layer can rewrite a quote inside the command. Usage:
#   sh 2026-12-09-driver-act.sh <payload.json> [tool]
# The payload path is a WSL path (/mnt/f/...). The tool defaults to shell.exec.
set -eu
PAYLOAD=${1:?payload json path}
TOOL=${2:-shell.exec}
DIR=/home/alacrity/popit-driver/runlogs/driver
HERE=$(cd "$(dirname "$0")" && pwd)
case "$HERE" in
  /[a-z]/*) HERE=/mnt/${HERE#/} ;;
esac
RUNNER=$HERE/2026-12-09-driver-run.sh

wsl.exe -d Debian -u root -- sh -c "cd /root; PATH=/usr/bin:/bin scp -q -o BatchMode=yes -i m0/id_ed25519 '$PAYLOAD' root@192.168.0.15:$DIR/payload.json"
if [ "$TOOL" != "shell.exec" ]; then
  # The runner prints the tool name literally; the default runner is for shell.exec only.
  wsl.exe -d Debian -u root -- sh -c "cd /root; PATH=/usr/bin:/bin /usr/bin/ssh -o BatchMode=yes -o ConnectTimeout=5 -i m0/id_ed25519 root@192.168.0.15 'popit-call $TOOL \"\$(cat $DIR/payload.json)\"'"
  exit
fi
wsl.exe -d Debian -u root -- sh -c "cd /root; PATH=/usr/bin:/bin scp -q -o BatchMode=yes -i m0/id_ed25519 '$RUNNER' root@192.168.0.15:$DIR/act.sh"
wsl.exe -d Debian -u root -- sh -c "cd /root; PATH=/usr/bin:/bin /usr/bin/ssh -o BatchMode=yes -o ConnectTimeout=5 -i m0/id_ed25519 root@192.168.0.15 'sh $DIR/act.sh'"
