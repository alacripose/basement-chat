# FBDH-002: owner accounts replace the one-time code

Date: 2026-12-09. Branch: `fbdh-002-desk-session-collab-origin`. PR 1.

## What changed

The one-time code is gone from the product. There is no startup mint, no `desk-code.txt`,
no code card, and no startup secret fallback. Accounts and sessions live in the existing
SQLite store with their own tables:

- `accounts`: username, role (`owner`/`system`), status (`active`/`disabled`), scrypt hash,
  failed-attempt count and lock time.
- `desk_sessions.account_id`: a session is valid only when it joins a live account with
  role `owner` and status `active`. Rows created by the old code with `account_id = 0` are
  ignored, so the old browser session could not become an owner session.
- `reset_tokens`: only a SHA-256 of an operator-issued, 15-minute, single-use token.

Passwords are `scrypt$N$r$p$salt$hash` (N=32768, r=8, p=1) through OpenSSL
`EVP_PBE_scrypt`; 16-byte salt, 32-byte hash. The plain value is never stored, logged, or
returned. The sign-up page is open only while no account exists; after the first owner is
created it is closed. Sign-in, sign-up and reset are server-rendered forms. The CSP
`form-action` is `'self'`; cookies stay HttpOnly, Secure, SameSite=Strict, hashed at rest,
expiring and revocable. Gate refusals are unchanged: `401 desk-signin-required`,
`403 role-not-authorized`, `400 response-unsigned`, `403 stop-instruction-refused`.

Reset without email: `deploy/reset-token.sh <user>` (or the binary's `--issue-reset`) prints
a token once on the host. The token is spent once, expires in 15 minutes, and clears any
lock while revoking every session for the account.

## Gate (host, temporary store)

`sh probes/2026-12-09-fbdh-role-collab-test.sh` against a freshly built binary on port 8453:
`gate=held`. Covered: owner sign-up lands signed in; the second sign-up is closed (403); the
sign-up cookie is HttpOnly, Secure, SameSite=Strict, Max-Age=2592000; the session token is
stored hashed (the cookie value matches 0 rows in `desk_sessions`); sign-out; wrong password
error; right password; system role 403; unsigned collab 400; stop 403; benign 200; in-app
password change; reset token accepted once and refused the second time; lock after 5 wrong
attempts and clear on reset; disabled account refused and no token issued; the code mint and
code file absent. The workflow creates the certificate in `$BASEMENT_DATA`; an earlier probe
deleted the whole directory and the CI server exited `certificate-file-absent`. The probe now
preserves that certificate and generates one only when none is present, so CI runs the same
gate. Build source sha256
`271690196bc3cfac3cba4a29a8515a49e57b041b9e67d6f590ecf8ca740097ab`;
binary sha256 `f48983bdf3f8c2fe7bdc2a167fb50d62824af0ba890ce745cc81b78a63be181d`.

## Live install

Documented root path `deploy/2026-12-09-fbdh-live-install.sh stage` then `install`:
`stop_exit=0`, `web_copied=1`, `install_exit=0`, `start_exit=0`; `/proc/<pid>/exe` and the
installed binary both `f48983bd…`. The service restarted twice more to carry the web-only
account-panel fix; the binary never changed and the signed-in session survived the restart.

Final live state (2026-12-09T05:00:39Z):

- binary sha256 `f48983bdf3f8c2fe7bdc2a167fb50d62824af0ba890ce745cc81b78a63be181d`
- unit `popit-basement-chat` active, MainPID 1239342, `--port 8443`, root
- `/`, `/sign-up`, `/sign-in`, `/reset`, `/index.pins.json`: 200
- `index.pins.json` sha256 `5c8aa01e51fa9b879bf8d69461d434336cf32c4688ae71642bdd76d7f2decb20`
- `/srv/basement-chat/data/desk-code.txt`: absent, and the startup path unlinks it if it
  ever reappears
- health: `held:true`, schema `basement-chat.identity/1`, TLS, key present

## Browser proof (visible Chromium on Debian `:0`, driver `shell.exec`)

Tasks 1384-1397. Screenshots are in `runlogs/authority/captures/`.

| Step | Task | Capture | sha256 |
| --- | --- | --- | --- |
| sign-up page renders | 1385 | `signup-accounts.png` | `8b595bd3…` |
| account created, chat shown | 1386 | `chat-created.png` | `3bc311b1…` |
| signed-in turn completes | 1389 | `turn-done.png` | `401af06d…` |
| sign out lands on sign-in | 1391 | `signin-page.png` | `8a813058…` |
| password sign-in lands in chat | 1394 | `signed-in.png` | `bb850410…` |
| in-app account panel | 1397 | `account-panel.png` | `9fe2ccd7…` |
| in-app password change | 1398 | `password-changed.png` | `24871e0b…` |
| sign in with the new password | 1399 | `signed-in-new.png` | `bb850410…` |

The owner account is `owner`, role `owner`, status `active`, hash prefix
`scrypt$32768$8$1$5`, length 114, last login `2026-12-09T05:21:57Z`. The initial password was
replaced in the Account panel in task 1398 (the note reads "Password changed. Other sessions
are signed out."); the old password no longer works. The new handoff password is in the answer
to the owner, not in this file; the owner should change it again.

The turn: "Hello from the new owner account. Reply in one short sentence." →
"Hello — I see you, and I'm holding the tub-photo work where it stands so you can tell me
what you want next." The stored row is `state=done`.

Missing-credential write, no cookie, from the driver host (task 1392):

```
POST /api/chat -> 401
{"refused":"desk-signin-required","detail":"this surface needs an owner session; sign in at /sign-in"}
```

The live store after the proof: `accounts` has one row (`owner`, active, the new scrypt hash,
last login 05:21:57Z); `desk_sessions` has the old inert `account_id=0` row, the revoked
sign-up session, the 04:56 session revoked at the 05:21:53 sign-out, and the live 05:21:57
sign-in session. `turns` has the done row. The old `desk_codes` rows are historical only: no
mint exists and no new row is written.

## Notes

- The account panel's inputs were re-framed as contour surfaces; the audit line went
  `refused: 5` → `0` and the final panel screenshot shows the clean state line.
- Two web-only reinstall passes were needed for that panel fix; the binary hash and the
  account session did not change across them.
- The live password is not in this receipt, the server log, or the database; only the
  scrypt hash is at rest. The panel change is proven by `password-changed.png` and the new
  password sign-in by `signed-in-new.png`; the new session is live.
- Collision: an attempted bash heredoc append to `web/styles.css` failed with `syntax error
  near unexpected token '('`; no content was written, and the edit was applied with the file
  editor instead. No heredoc was used after that.
