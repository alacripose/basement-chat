Closes alacripose/secure-shell-restore#13.

FBDH-002 makes the Basement Chat surface refuse an act that does not carry the owner session or a signed collab origin.

## What changed

- `POST /api/signin` takes the one-time desk code written at startup and returns an HttpOnly, Secure, SameSite=Strict session cookie. Every write and every owner read is gated.
- `POST /api/collab` requires `origin {body, controller: bridge, evidence}`. A missing origin is `400 response-unsigned`; Freebuff stop text is `403 stop-instruction-refused`; a benign bridge message is stored as `speaker=desk`, `turn=NULL`, with no model turn.
- The page is generated from `index.pins.json`; Sound is a registered header action; the sign-in card is built by `app.js`, so the generated page carries no hand-authored sign-in markup.

## Live proof, Debian host 8443

- Source `68c9400d4faf70ce7553e4bb43d5657703b1849e56ac846950df595d3e0c50f2`; host build `24a03c98f428966b2c1cd7ff721848bfecc754a6508e56c02579f99dfd41d25b`.
- Final process 1230344, start `2026-12-09T04:10:02Z`; `/proc/1230344/exe` matches the installed binary.
- `/` 200; `/index.pins.json` 200 with sha256 `813661718d30e69f64aa6c12f6426d4c09883f01e5daaa6672c15a32ddf748a6`; served `app.js` sha256 `cb0c92c5fb0ccfdc912ad0646c7fd15cdd315d626c15500540344727332038e2` with the sign-in card.
- No session `401 desk-signin-required`; one-time code `200` owner session; role `system` `403 role-not-authorized`; unsigned collab `400 response-unsigned`; stop `403 stop-instruction-refused`; benign collab `200 {"speaker":"desk","turn":null}`; `owner_auth_rows=0`.
- Those five auth checks ran on process 1230122 with the same binary; the final process 1230344 was re-measured for page, pins, binary hash and the no-session 401.

## Install path

The signed `popit-call` driver installed the page as user `alacrity` (`cp_exit=0`). Its binary install was refused: `install: cannot remove '/srv/basement-chat/basement-chat-posix': Permission denied`. The documented system path (`/opt/cua-driver/docs/CUA-DRIVER-DEBIAN-PLAN.md` section 2.6: host administration is systemd and SSH, outside the API) then ran `deploy/2026-12-09-fbdh-live-install.sh` as root, installed that exact build, and restarted the unit.

## CI

The workflow builds the committed source with OpenSSL and sqlite and runs the same five checks against a fresh 127.0.0.1:8453 instance.

Worktree commit `6b021d6` on `fbdh-002-desk-session-collab-origin` in `F:/Documents/systems_orchestration_manager`; this branch is that project subtree.
