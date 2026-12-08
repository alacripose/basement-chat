# AP-FB-BC-002 rev 2.0 — the turn is durable, and the harness can deploy its own repair

Date: 2026-12-08. Contract: AP-FB-BC-002 rev 2.0 (corrected scope), Articles 2.2, 3.3, 3.4, 4.3–4.5, 6.3, 9
(B, D, E, F, G, H, P). Project: Basement Chat PWA. Service: `popit-basement-chat` on the Debian host.

## What was reported

The owner sent a screenshot: the page's header read `connection lost`, and the log carried
`The request did not get an answer: Load failed. Your words are kept — send again.` His sentence: *"Not good enough,
it needs to be able to continue on it's own and fix it's harness."*

## What was measured, before any change

The turn behind that message started at `2026-12-08T20:31:48Z` and was still executing tool rounds at
`2026-12-08T20:36:30Z` — five minutes of `sh` and `read_file` rows landing in the store — while the page had
already given up at `20:33:58Z`. The process was healthy throughout; the answer was never lost. What was lost was
the *request*: `POST /api/chat` held the whole model loop (up to six tool rounds, each with up to three admission
attempts and a 240 s upstream read timeout) inside one TLS connection that sent no byte until the end. A phone
drops an idle connection long before that, so the page reported a failure for work that was still running.

The previous revision kept the words and said so. That is not continuation: it asks the owner to send the message
again, which is the repeated-prompt failure AP-FB-BC-002 Art. 10.1 names.

## What changed

**A turn is a stored row, not a connection.** `turns(id, state, text, image, reply, error, code, model, partial,
attempts, created_at, updated_at)`.

- `POST /api/chat` validates, stores the user row once under the turn id, inserts the turn as `running`, starts
  `turn_body` on its own detached thread and answers `{"turn":…,"state":"running"}`. The message may carry its own
  `turn` id, so a resend is the same turn rather than a second message; a failed turn is retried under the same id
  without storing the words again.
- `GET /api/turn/<id>` reads the row: `running` with the partial text as it streams, then `done` with the answer, or
  `failed` with a named code and the reason. `GET /api/turn` returns the newest running turn.
- `turn_resume_all()` runs at boot, before the listener opens: every turn still `running` belongs to a process that
  ended mid-answer and is re-run, with its acts already in the history as tool rows so the model continues from what
  it had done. Three interrupted attempts close the turn as `turn-interrupted` instead of looping.
- `/health` reports `turns`.
- A 200 carrying neither text nor a tool call is no longer accepted as an answer. Measured in the first probe run:
  two of four turns were closed with an empty reply. The turn now asks again and, after six empty answers, reports
  `model-answer-empty` rather than drawing a blank bubble.

**The page follows the row.** `app.js` posts once with a generated turn id, then polls `/api/turn/<id>`: the partial
text is painted while the turn runs, a dropped poll shows `reconnecting` and keeps polling through a restart, and a
page that loads while a turn is running joins it (`resumeTurn`). The words are returned to the box only in the one
case where the server says it never held the turn. Service worker shell bumped to `basement-chat-v8`.

**The harness repairs itself instead of being restarted by a request.** The `deploy` tool builds
`/srv/basement-chat/build.sh` into `bb.new`, stages it as `basement-chat-posix.next`, and sets a flag. When the
current turn's answer is committed, the harness fires a transient `systemd-run` unit that installs the staged
binary and restarts `popit-basement-chat`. The restart therefore lands *after* the answer is durable, and the page
picks the turn back up across it. The raw `systemctl restart popit-basement-chat` refusal stays: a request may not
detach the process hosting it, but the harness may now replace itself on its own terms.

## How it was verified

`probes/2026-12-08-ap-fb-bc-002-r2-durable-turn.sh`, run on the Debian host against the live service:
**18 passed, 0 failed.**

| test | result |
|---|---|
| A — message accepted as a turn, answer readable by id | pass (`reply: one`) |
| B — client killed after 1 s (`curl -m 1`); turn still completes | pass (`reply: two`) |
| C — `systemctl restart` in the middle of a turn | pass — turn re-run on boot, `done`, restart observed |
| D — `deploy` builds and stages; next completed turn triggers the install and restart | pass — `deploy swap exit 0`, `ActiveEnterTimestamp` 20:58:23 → 20:58:56, installed binary identical to the staged one |
| E — health, `deploy` advertised, turns reported, history, turn index, page served, page carries the follower | pass (7/7) |

The served page now contains `followTurn`; `/health` lists `"tools":[…,"deploy"]` and `"turns":{"running":0}`.

DevKit session, `probes/2026-12-08-devkit-session.mjs` (frames: `probes/mcp-r2/frames.jsonl`, summary:
`probes/mcp-r2/summary.json`): selftest **159/159**; `judge` refused `probes/legacy_probe.py`
(`python-shell-refused`) and allowed the ticketed Rust act; the shared pad took an insert, a delete and an insert and
read back both times; `say` + `transcript` read 10 lines; the JSON-RPC envelope was refused by name
(`non-streamed-format`).

## What is not done

- **The phone was not driven.** The page change is verified by the served asset and the request-level tests, not by
  a window: no screenshot of the new follower on the owner's phone exists.
- **Concurrent turns share one `live` buffer.** `/api/live` is still one global text; the page no longer uses it, but
  it is not per-turn.
- **A persistent provider outage** is still not induced; `model-unreachable` and `model-answer-empty` are the honest
  outcomes, and the turn resumes on a restart but not across a provider coming back without a new send.
- **The devkit stream has no file or Debian door** (19 tools, none performs a read/write/run act on the host). The
  project source edits were performed directly under the authority of Art. 2.3/5.3 and recorded as such in
  `logs/authority/2026-12-08-devkit-has-no-file-or-debian-door.jsonl`; they are not described as kit-carried.
- **The two earlier rev 1.0 acceptance gaps** (no induced provider outage, no independent verifier) remain as
  recorded in the rev 1.0 record.
- **GitHub publication is refused.** The evidence comment for issue #12 answers **403** on
  `GITHUB_CREATE_AN_ISSUE_COMMENT`; the issue is open and unlocked, so this is a token/permission refusal. The
  evidence is in this record, the registry and `probes/mcp-r2/`, and the publication is recorded as outstanding.
- AP-FB-BC-002 rev 1.0 and rev 2.0 full texts are still not archived under `agreements/`; the registry marks both as
  outstanding registration.
