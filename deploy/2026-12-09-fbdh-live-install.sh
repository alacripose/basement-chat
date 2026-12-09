#!/bin/sh
# FBDH-002 live install, following deploy/2026-12-09-recovery-install.sh and steer-install.sh.
# Runs on the Debian host as root. `stage` backs up, takes the shipped source into the build path and
# builds bb.new with the project's own build.sh. `install` stops the unit, installs that exact binary,
# starts it, and prints the binary hash, the page, the pins and the process start.
set -eu
cd /srv/basement-chat
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
STAGE=/srv/basement-chat/incoming
SAVE=/srv/basement-chat/runlogs/deploy/$STAMP
phase=${1:-stage}

case "$phase" in
stage)
  mkdir -p "$SAVE"
  cp -a basement-chat-posix "$SAVE/basement-chat-posix"
  cp -a web "$SAVE/web"
  cp -a server/posix/basement_chat_posix.cpp "$SAVE/basement_chat_posix.cpp"
  cp -f "$STAGE/basement_chat_posix.cpp" server/posix/basement_chat_posix.cpp
  echo "== stage $STAMP $(date -u) =="
  sha256sum server/posix/basement_chat_posix.cpp
  ./build.sh
  echo "build_exit=$?"
  sha256sum bb.new
  ;;
install)
  echo "== install $STAMP $(date -u) =="
  systemctl stop popit-basement-chat
  echo "stop_exit=$?"
  install -m 755 bb.new basement-chat-posix
  echo "install_exit=$?"
  sha256sum basement-chat-posix
  systemctl start popit-basement-chat
  echo "start_exit=$?"
  sleep 3
  systemctl is-active popit-basement-chat
  PID=$(systemctl show -p MainPID --value popit-basement-chat)
  echo "main_pid=$PID"
  sha256sum "/proc/$PID/exe"
  systemctl show -p ActiveEnterTimestamp -p ExecMainStartTimestamp -p User popit-basement-chat
  curl -sk -o /dev/null -w 'page_http=%{http_code}\n' https://127.0.0.1:8443/
  curl -sk -o /srv/basement-chat/incoming/live-pins.json -w 'pins_http=%{http_code}\n' https://127.0.0.1:8443/index.pins.json
  sha256sum /srv/basement-chat/incoming/live-pins.json web/index.pins.json
  curl -sk https://127.0.0.1:8443/health
  echo
  echo "sound_buttons=$(grep -c 'id="sound"' web/index.html || true)"
  echo "clear_buttons=$(grep -c 'id="clear"' web/index.html || true)"
  echo "signin_markers=$(grep -c 'deskSignIn' web/app.js || true)"
  ls -l data/desk-code.txt
  ;;
*)
  echo "usage: $0 stage|install" >&2
  exit 2
  ;;
esac
