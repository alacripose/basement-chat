# 2026-12-08 — the answer is readable while it is being written (R4)

## The transport, and why it is the smallest one

The server already reads upstream over a verified TLS socket to one host with one key. R4 needed the answer
to be visible while the turn is open, so the change is in the *read discipline*, not in the authority:

- upstream request carries `"stream": true` (one flag, same body otherwise, same host, same TLS verification);
- `deepseek_stream_call` parses headers as soon as they land, decodes `Transfer-Encoding: chunked`
  incrementally, and hands each complete `data:` line to a callback before reading more;
- `stream_absorb` joins text deltas and rebuilds tool-call fragments by their delta index;
- `stream_body` synthesises the *same* JSON shape the non-streaming path produced, so everything after that
  point — the tool executor, its record strings, its digests, the stored row — is one code path, untouched;
- `GET /api/live` returns `{open, seq, text}` under a mutex; the page samples it every 400 ms into a live
  bubble and drops that bubble when the turn ends, then re-reads the store.

No WebSocket, no chunked page response, no second executor, no change to TLS/HSTS/CSP. `/api/live` grants no
authority: it is read-only and stores nothing.

## Measured, in the packaged browser against the restarted service

Prompt: four plain paragraphs, ~350 words, ending in `FINISHED`. Sampler in the page every 700 ms.

| sample (ms) | live text (chars) | busy |
|---|---|---|
| 0 … 9813 | 0 | true |
| 10500 | 88 | true |
| 11902 | 361 | true |
| 14703 | 756 | true |
| 17500 | 1066 | true |
| 19602 | 1237 | true |
| end | 2357 | false |

47 samples, **31 with growing text while `busy` was true** — growth began 10.5 s into a turn that ran past
19.6 s, so this is not the end-of-turn re-read.

**Identical to the stored row:** live text `sha256 a9f1d75a20705a91f8afc2e61b2446b5587f6fdb7d83bceedb425b0f6616a7db`,
length 2357; the assistant row 72 in `/srv/basement-chat/data/chat.db` has the same digest, length and tail
(`…should be held to FINISHED.`). No truncation, no duplicated tail.

**The tool loop still records.** After the transport change: `sh exit 0 :: echo stream-check ::
sha256:be5253de49714e35d1f1b9a311ae1cdf2334554` stored as row 73, user 74, answer 75 `stream-check`; the
page's act list went 28 → 29.

## Unchanged, checked rather than assumed

- `Strict-Transport-Security`, `X-Content-Type-Options`, `Referrer-Policy` and the CSP on `/api/live` are the
  same header block as every other route (read from the socket with `curl -skI`).
- `/health` still reports contract `67d6b350…f475`, 228667 bytes, six tools, `desktop_link: up`.
- Rebuilt with the existing flags (`g++ -O2 -std=c++17 -Wall … -lssl -lcrypto -lsqlite3 -pthread`), installed
  to `/srv/basement-chat/basement-chat-posix`, `systemctl restart popit-basement-chat`, `active`, page served.

## Note on the old path

`deepseek_call` is now unused and warns as such; it is kept as the non-streaming reference beside
`deepseek_stream_call`, the same way `file_present` and `append_file` are already kept. No suppression added.

## Stages

Ticket: issue #12, comment posted with this table. Branch: `fix/basement-chat-user-input`. Commit: below.
CI: none — the office checkout still has no git remote, so nothing was pushed and no checks ran.
Publication: the issue and its comment.
