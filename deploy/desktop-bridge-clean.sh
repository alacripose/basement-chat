#!/bin/sh
# Runs inside WSL as root. Its own command line does not contain the supervisor's name, so the pkill
# below cannot match the shell that is running it (the earlier inline attempt died on exactly that:
# a pattern that matched the caller).
pkill -f /root/desktop-bridge-supervisor.sh 2>/dev/null
pkill -x ssh 2>/dev/null
pkill -x sshd 2>/dev/null
rm -f /run/desktop-bridge-supervisor.pid /run/desktop-bridge-supervisor.lock
sleep 1
echo "supervisors left: $(ps -eo args | grep -c '[d]esktop-bridge-supervisor')"
echo "listeners on 2222: $(ss -ltn | grep -c ':2222 ')"
