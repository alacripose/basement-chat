#!/bin/sh
# Build the Debian host's harness binary from this project's source.
#
# The harness calls this from its own `deploy` tool: the build lands in bb.new, the harness stages it as
# basement-chat-posix.next, and the swap is installed after the current turn's answer is stored. A failed build
# leaves the running binary untouched.
set -e
cd /srv/basement-chat
g++ -O2 -std=c++17 -Wall -o bb.new server/posix/basement_chat_posix.cpp -lssl -lcrypto -lsqlite3 -pthread
