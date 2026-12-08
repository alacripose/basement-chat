# 2026-12-08 — code mode on the page (R9), and R11 measured mid-turn

## What a person can now do without leaving the page

A **Code** button in the header opens a panel with a path field, Read and Save, an editor, and a command
field with Run. Every button posts to `POST /api/act`, which is the same `tool_call()` executor the model
uses, stores the same `tool` row shape with its own digest, and then appends the new act to the activity
list. There is no second, weaker door: the page inherits the model's guards because it is the same code.

## Exercised live, in the packaged browser, no reload

| step | act row | result |
|---|---|---|
| Save `alpha` to `/srv/basement-chat/data/code-proof.txt` | `write_file exit 0` | file created |
| Read it back | `read_file exit 0` | editor showed `alpha` |
| Change to `alpha beta`, Save | `write_file exit 0` | file rewritten |
| Run `cat /srv/basement-chat/data/code-proof.txt` | `sh exit 0` | panel showed `alpha beta` |

Activity list went 22 → 24, each act its own row. Console held five `405` entries, all `POST
/api/refuse` — the page's own deliberate negative self-check in `web/contour.js:239`, not a failure of
this work. No reload at any point.

Boundary kept: the executor is the same one, the TLS/HSTS/CSP posture is unchanged, the contract digest
in `/health` is still `67d6b350…f475`, and `/api/act` adds no bypass of the tool guard logic. What it
does add is the owner's own LAN page being able to act directly, which is the same authority the chat
already had (anyone who can POST `/api/chat` can ask the model to run the same command). That is stated,
not hidden.

## R11, measured under an open request

First attempt: a 36.6 s turn (24 → 26 acts) was sampled at 13.4 s and showed **no** new act, so it did
not prove mid-turn painting. Second attempt was built for it: `echo one`, then `sleep 12; echo two`.
Sampled 14.5 s after the send with the request still open:

```
{"acts":27,"before":26,"busy":true,"dtMs":14463,
 "last":"sh exit 0 :: echo one :: sha256:2c8b08da5ce60398e1f19af0e5dc"}
```

The list grew while `busy` was true, which cannot be the end-of-turn `history()` re-read. R11 is
`Verified`.

## Delivery stages, stated plainly

- Ticket: https://github.com/alacripose/secure-shell-restore/issues/12 (comment
  [#issuecomment-7527204739](https://github.com/alacripose/secure-shell-restore/issues/12#issuecomment-7527204739)).
- Branch: `fix/basement-chat-user-input`, local.
- Commit: see this file's commit.
- CI: none. The office checkout has no git remote, so nothing was pushed and no checks ran.
- Publication: this issue and its comment. Nothing else.

## Still open

R4 streaming, R12 six memory planes, R13 CUA through the attested driver, R14 the §2 action fields, R17
the contract's tests A–G, and under R9 a diff/patch act and a test-run affordance.
