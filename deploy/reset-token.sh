#!/bin/sh
# Issue a one-use password reset token for an account on the Debian host.
# Run as root. The binary prints the token once on stdout and stores only its SHA-256 hash.
set -eu
if [ "$#" -ne 1 ]; then
  echo "usage: $0 <username>" >&2
  exit 2
fi
exec /srv/basement-chat/basement-chat-posix --data /srv/basement-chat/data --issue-reset "$1"
