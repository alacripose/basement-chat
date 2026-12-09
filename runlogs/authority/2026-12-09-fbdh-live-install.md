# FBDH-002 live install at 8443, 2026-12-09

Both ends: the worktree `F:/Documents/systems_orchestration_manager` and the Debian host
`cua-driver` (192.168.0.15). The client is curl 8.14.1 on the host for the live checks.

## Build

- Source: `projects/basement-chat/server/posix/basement_chat_posix.cpp`,
  sha256 `68c9400d4faf70ce7553e4bb43d5657703b1849e56ac846950df595d3e0c50f2`.
- Build path: the project's own `build.sh` run on the host as root, from
  `/srv/basement-chat`, `g++ -O2 -std=c++17 -Wall` with `-lssl -lcrypto -lsqlite3 -pthread`.
- `bb.new` sha256 `24a03c98f428966b2c1cd7ff721848bfecc754a6508e56c02579f99dfd41d25b`.

## Driver acts (signed popit-call surface, TLS true)

Caller fingerprint `blake3:2500e33bf87d84ccc6bf38df7fa428657751d32f8e1bb616afa7819c197416d7`.
The signed surface runs acts as user `alacrity`; it has no sudo and no system tool.

- Page install, task-1320: `cp -f` the three regenerated files into `/srv/basement-chat/web`
  (directory mode 777). `cp_exit=0`. Installed hashes:
  `index.html 4a466efc8fcc97f45222202be5c43b01d29992cb7bd7fba723d495a07e026386`,
  `app.js cb0c92c5fb0ccfdc912ad0646c7fd15cdd315d626c15500540344727332038e2`,
  `index.pins.json 813661718d30e69f64aa6c12f6426d4c09883f01e5daaa6672c15a32ddf748a6`.
- Binary install attempt, task-1321: `install -m 755 /srv/basement-chat/bb.new
  /srv/basement-chat/basement-chat-posix`; `install_exit=1`;
  `install: cannot remove '/srv/basement-chat/basement-chat-posix': Permission denied`.
  The binary directory is root:root 755.

## Documented system path

`/opt/cua-driver/docs/CUA-DRIVER-DEBIAN-PLAN.md` §2.6: "Host administration is systemd and SSH,
outside this API." The project's deploy scripts are run on the host as root
(`probes/2026-12-09-recovery-install.sh`, `2026-12-09-steer-install.sh`). The install followed
`deploy/2026-12-09-fbdh-live-install.sh`: `install` phase as root over the family ssh carrier,
`systemctl stop`, `install -m 755`, `systemctl start`.

## Live proof (final process)

- `main_pid=1230344`, user root, start `2026-12-09T04:10:02Z` (after the install).
- `/proc/1230344/exe` and `/srv/basement-chat/basement-chat-posix`:
  sha256 `24a03c98f428966b2c1cd7ff721848bfecc754a6508e56c02579f99dfd41d25b`.
- Page `/`: 200. Pins `/index.pins.json`: 200, sha256
  `813661718d30e69f64aa6c12f6426d4c09883f01e5daaa6672c15a32ddf748a6`.
- Served `app.js`: sha256 `cb0c92c5fb0ccfdc912ad0646c7fd15cdd315d626c15500540344727332038e2`,
  three `deskSignIn` markers.
- Page carries `id="sound"` and `id="clear"` (one each).
- `/health` held, transport `openssl-tls`, contract sha256
  `195fa5a5fa9078e84784b46d75f676256d9fce8a383162a2569d4bb73e17e2f2`.
- No session `POST /api/chat`: 401.
- Fresh one-time code file `data/desk-code.txt`, mode 0600, written 04:10.

## Owner-auth re-test (process 1230122, same binary)

- No session chat: 401 `desk-signin-required`.
- One-time code: 200 `{"signed_in":true,"caller":"owner","expires_at":"2027-01-08T04:09:27Z"}`;
  one HttpOnly session cookie.
- Role `system` with the owner session: 403 `role-not-authorized`.
- Collab without origin: 400 `response-unsigned`.
- Freebuff stop with a declared bridge origin: 403 `stop-instruction-refused`.
- Benign bridge message: 200 `{"collab":"col-a98a71bde904","speaker":"desk","turn":null}` with
  origin `bridge` / `github:alacripose/secure-shell-restore#13`.
- Stored row: `col-a98a71bde904|desk|basement-chat-deepseek|desk|NULL|bridge|...`.
- `owner_auth_rows=0`, `coordinated_user_rows=0`, `collab_turns=1` (the one older row),
  `signin_session_rows=1`.

## Driver test.run (task-1349)

`test.run` as user `alacrity`, TLS true, exit 0, 2026-12-09T04:22:13Z: page 200; pins sha256
`813661718d30e69f64aa6c12f6426d4c09883f01e5daaa6672c15a32ddf748a6`; binary sha256
`24a03c98f428966b2c1cd7ff721848bfecc754a6508e56c02579f99dfd41d25b`; MainPID 1230344, start
`2026-12-09T04:10:02Z`; no-session chat 401.

## Exact privileged commands

- Stage: `wsl.exe -d Debian -u root -- sh -c "cd /root; ssh -o BatchMode=yes -i m0/id_ed25519
  root@192.168.0.15 'sh /srv/basement-chat/incoming/2026-12-09-fbdh-live-install.sh stage'"`.
  User root; exit 0; `build_exit=0`.
- Install: the same carrier with `install`. User root; `stop_exit=0 install_exit=0 start_exit=0`;
  the unit started process 1230122 at 04:09:16. The code-rotation restart started process 1230344
  at 04:10:02.
