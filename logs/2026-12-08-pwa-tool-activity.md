# 2026-12-08 — the PWA shows the harness acting (contract pass, D1–D6)

Owner contract: *Basement Chat PWA Development — Civilian Work, Performance, and Delivery Contract*,
received 2026-12-08. §4 is explicit: *"The DevKit is a tool boundary, not a filesystem boundary."*
The devkit here is `orchestration-devkit` (`devkit-example.exe`), and this pass used it directly.

## D1 — baseline (inspected, not assumed)

| fact | measured |
|---|---|
| Service | `popit-basement-chat.service` active on the Debian host, `https://basement.local:8443`, TLS via OpenSSL |
| Page | `web/index.html`, `web/app.js`, `web/styles.css`, `web/sw.js` served from `/srv/basement-chat/web` by name table |
| History | SQLite `messages(id, at, role, content, model, request_id, agent_id, digest)`, last 24 rows sent upstream |
| Model call | `POST /api/chat` → `api.tokenrouter.com`, non-streaming (`"stream":false`), `max_tokens 1200`, ≤6 tool rounds |
| Tools sent | `sh`, `read_file`, `write_file`, `desktop`, `list_dir`, `edit_file` (this session's earlier pass) |
| `/health` | reports `tools`, `contract_sha256 67d6b350…f475`, `desktop_link` |

## D2 — the defect this pass fixed

The harness stored a `tool` row for every act and painted nothing during a request. `app.js` painted
only what a send returned, and it rendered stored history through a bubble that treated every non-assistant
row as plain text. Consequences: a tool loop of six rounds read as one frozen "Thinking" button, and after
a reload the acts appeared as ordinary chat bubbles with raw `sh exit 0 :: …` text.

Contract §10.2 requires *"Clear presentation of tool activity and results"* and §10.4 requires that
*"Interaction must remain coherent during long-running operations."*

## D3/D4 — implemented

`web/app.js`:

- `actLine()` renders a stored tool row as one line: the operation, its exit state and the digest prefix,
  cut at 220 characters.
- `bubble()` gives a `tool` row its own class and does not run the markdown renderer over it.
- `painted` tracks what is on screen by `at|role|content-prefix`, so a poll only appends new rows.
- `tail()` polls `/api/history` every 2.5 s while a request is open, so acts appear as they are stored.
- On a delivered turn the log is re-read (`history()`), which replaces the optimistic bubble with the
  stored row and surfaces every act from the loop. On a refused turn the person's own bubble is kept:
  the server stores nothing for a refusal, and re-reading would erase the words they just typed.

`web/styles.css`: `.msg.tool` is a monospace line with a gold left edge and no bubble fill.

## D5 — verification actually run

| check | result |
|---|---|
| office vs host bytes | `app.js ffccca31…9a4a`, `styles.css ffe8f2a7…15fd` identical in both places and identical to what `GET /app.js` and `GET /styles.css` return over TLS |
| page load | packaged Chromium at `https://basement.local:8443/` loaded with title `Basement Chat`, no interstitial, **console empty** |
| acts painted | the live accessibility tree shows each stored act as its own article: `sh exit 0 :: hostname; uname -r; systemctl is-active popit-basement-chat :: sha256:…`, `write_file exit 0 :: /srv/basement-chat/tool-proof.txt …`, `desktop exit 0 :: hostname; ls /mnt/f/Documents …` |
| syntax door | **not available.** `devkit-example run --program node -- --check web/app.js` answers `run-script-program-refused`; the page load with an empty console is the check that replaced it |
| polling path | exercised against the live server: `tail()` is defined, fetched, and appended nothing already on screen (49 rows before, 49 after, 17 tool acts, `painted` 49, no duplicate), so the diff is idempotent. It was **not** observed appending a brand-new row during a live tool loop |

## D6 — delivery

- Files: `projects/basement-chat/web/app.js`, `projects/basement-chat/web/styles.css`.
- Deployed to `/srv/basement-chat/web/` on the Debian host; no service restart needed (assets are read
  per request).
- Commit on `fix/basement-chat-user-input` in this office; this office has no remote, so the record is
  the commit plus this file. No GitHub ticket was opened in this pass.
- Kit acts used: `run` (the `node` check, refused by name), `read`/`list` were available but the page
  files were read with the editor before the door was identified — recorded here rather than hidden.

## Outstanding, and honest about it

1. The live polling path is unverified; only the stored-history render was seen.
2. Streaming is still absent (`"stream":false`); §10.1 asks for it where supported.
3. The six memory planes, CUA through the attested driver and the §2 action-record fields remain
   unbuilt (ticket `logs/tickets/2026-12-08/harness-civilian-contract.md`).
4. The kit has no JavaScript check door; `node` is refused by the program allowlist.
