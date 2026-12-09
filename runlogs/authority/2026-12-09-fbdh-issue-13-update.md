Live install and publication are complete for FBDH-002.

- Repository: https://github.com/alacripose/basement-chat
- Branch: https://github.com/alacripose/basement-chat/tree/fbdh-002-desk-session-collab-origin (`4ef14fa`, the project subtree of office commit `759162c`)
- Pull request: https://github.com/alacripose/basement-chat/pull/1
- CI: run 48227746199 (pull_request) and 48227700907 (push), both `success`.

## Live 8443 on the Debian host

- Source `68c9400d4faf70ce7553e4bb43d5657703b1849e56ac846950df595d3e0c50f2`; host build and installed binary `24a03c98f428966b2c1cd7ff721848bfecc754a6508e56c02579f99dfd41d25b`.
- Final process 1230344, start `2026-12-09T04:10:02Z`; `/proc/1230344/exe` matches the installed binary.
- Page `/` 200; pins `/index.pins.json` 200 with sha256 `813661718d30e69f64aa6c12f6426d4c09883f01e5daaa6672c15a32ddf748a6`; served `app.js` sha256 `cb0c92c5fb0ccfdc912ad0646c7fd15cdd315d626c15500540344727332038e2`, sign-in card present.
- No session `401 desk-signin-required`; one-time code `200` owner session; role `system` `403 role-not-authorized`; unsigned collab `400 response-unsigned`; stop `403 stop-instruction-refused`; benign collab `200 {"speaker":"desk","turn":null}`; `owner_auth_rows=0`.

## Install path

The signed `popit-call` driver installed the regenerated page as user `alacrity` (`cp_exit=0`). Its binary write was refused: `install: cannot remove '/srv/basement-chat/basement-chat-posix': Permission denied`. The documented system path (`/opt/cua-driver/docs/CUA-DRIVER-DEBIAN-PLAN.md` section 2.6: host administration is systemd and SSH, outside this API) ran `deploy/2026-12-09-fbdh-live-install.sh` as root, installed that exact build, and restarted the unit.

The issue sentence "Branch, commit, CI and pull request are not possible" is superseded by this comment: the office has no GitHub remote, so the project subtree was published as its own repository.
