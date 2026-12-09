#!/bin/sh
# Runs on the Debian host. Feeds the exact payload bytes to the signed driver surface.
# The payload and this runner are placed beside each other by 2026-12-09-driver-act.sh.
exec popit-call shell.exec "$(cat /home/alacrity/popit-driver/runlogs/driver/payload.json)"
