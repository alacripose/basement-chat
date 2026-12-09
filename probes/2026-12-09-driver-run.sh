#!/bin/sh
# Runs on the Debian host. Feeds the exact payload bytes to the signed driver surface.
# Usage: act.sh <tool>. The payload and this runner are placed beside each other by
# 2026-12-09-driver-act.sh.
exec popit-call "$1" "$(cat /home/alacrity/popit-driver/runlogs/driver/payload.json)"
