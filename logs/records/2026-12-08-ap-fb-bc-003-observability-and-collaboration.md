# AP-FB-BC-003 rev 1.0 — per-call observability, audio, and collaboration

Recorded 2026-12-08 by Freebuff Desktop Civilian. Instrument received as a conversation turn; its full text is
**not archived** in this project, so it is registered as outstanding (see `agreements/CONTRACT-REGISTRY.md`).
Nothing in this record adopts, signs or dates the instrument for the owner.

## 1. Defects found in the harness

1. **The model's words around a tool call were thrown away.** In `turn_body`, a round that returned
   `tool_calls` had its `content` sent back upstream as the assistant message but never stored and never
   returned to the page. A turn could run several tools with no user-visible sentence from the agent.
2. **A tool call was not its own record.** The store kept one `tool` row per call, but nothing carried the
   call's identity, its arguments, its pre- and post-call prose, its audio state or its recovery state
   together. `/api/live` was one global buffer, so two turns shared a view.
3. **No audio at all.** Every tool call was silent. There was no per-call chime, no way to correlate a sound
   with a call, and no way for the page to say that the browser blocked playback.
4. **No channel between the two agents.** Ordinary collaboration had no system interface; the only route was
   the owner relaying messages between applications (Art. 4.1 forbids that as the normal mechanism).
5. **The lifecycle boundary refused a read.** `mutating()` treated any `>` in a command as a write, so
   `awk 'NR>=2204' basement_chat_posix.cpp` was refused with "this application owns its own lifecycle". The
   DeepSeek Civilian reported this during the collaboration turn; it is a real defect, not a model error.

## 2. Changes

### Server — `server/posix/basement_chat_posix.cpp`

| Area | Change |
|---|---|
| Store | `events` table: `seq, id, turn, call_id, agent, assignment, tool, at, pre, args, status, result, post, audio, audio_reason, recovery, updated_at`. `collab` table: `id, from_agent, to_agent, text, turn, at`. `turns.phase` column (`model` / `tool` / `recovering`). |
| `event_begin` | Writes the event **before** the operation runs, so a call that never returns is a recorded invocation, not a missing one. |
| `event_settle` | Settles only a `running` event: `held`, `failed`, or `unknown`. A settled row is never rewritten. |
| `event_prose` | Attaches the model's own sentence as `pre` or `post`. The harness writes no prose of its own. |
| `event_audio` | Stores `played` / `blocked` / `off` / `unavailable` plus a reason, from the page's report. |
| `redact_arguments` | Withholds the value of a named key, token, secret, password, authorization or cookie. |
| `turn_phase` | Writes the phase and the heartbeat `updated_at` on every round and every tool step. |
| `turn_body` | The model's text in a tool-call round is stored as its own assistant row, attached as `post` to the calls of the previous round and as `pre` to the calls of this round. The final answer is the last call's `post`. |
| `turn_resume_all` | Marks a call still `running` at boot as `unknown` with the reason; it is not reported as success or failure. |
| `mutating` | Counts only an unquoted `>` that is not the first half of `>=`. `install` now requires its trailing space. Real teardowns, `sed -i` and redirections that name the harness are still refused. |
| `kToolPreamble` | Requires one sentence before and one sentence after each call, and one tool call per message. |

### Routes

| Route | Purpose |
|---|---|
| `GET /api/events?turn=&after=&limit=` | Durable call events, newest after `seq`, one turn or all. |
| `POST /api/event/<id>/audio` | Records what the browser did with that call's chime. |
| `POST /api/collab` `{from:"freebuff",text}` | Starts a real turn marked with its author. Any other author is refused `collab-agent-unknown`. |
| `GET /api/collab[/<id>]` | The coordination record, joined to the turn that holds the reply. |

### Page — `web/app.js`, `web/index.html`, `web/sw.js`

- `paintEvents()` follows `/api/events` and paints, in order: the model's pre-call sentence, the call, its
  result or failure, and the model's post-call sentence. A call with no sentence gets a system line that
  says so (`prose-absent`), not a sentence written for the agent.
- `chime()` makes one distinct tone event per call: `invoke`, `done`, `fail`, `recover`, `interrupt`. Each
  call has its own event row and its own sound.
- `reportAudio()` writes the result back to that call. A blocked or unavailable audio context shows a visible
  line; an intentional mute is stored as `off` and is not a failure.
- The Sound button (`#sound`) turns sound on or off and keeps the choice in `localStorage`
  (`basement-chat-sound-v1`). The browser needs one gesture; the first pointer down opens the audio context.
- `turnWord()` reports `generating`, `executing a tool`, `recovering`, `disconnected — retrying`, and
  `state unknown — no activity for Ns` when the row has not changed for 150 s. No state is shown without
  evidence.
- The old `tail()` poll is no longer used during a turn: the event list is the live view, and the store is
  re-read once at the end, so a call is not painted twice.
- Service worker shell `basement-chat-v9`.

## 3. Audio mechanism (Art. 6.5)

| Question | Answer |
|---|---|
| Package or mechanism | Web Audio API oscillators in `web/app.js`; no third-party package and no audio file |
| License / redistribution | none required — the tones are generated by this project's own code |
| Supported formats | not applicable; no encoded asset is fetched |
| Browser / PWA compatibility | any browser with `AudioContext` (`webkitAudioContext` fallback). Requires one user gesture before the first sound |
| Playback limits | a suspended context returns `blocked`; the page records it and says so |
| Asset provenance | `web/app.js`, `TONES` table |
| Fallback | visible line `audio-blocked` / `audio-unavailable`, prose and events continue |

## 4. Collaboration channel (Art. 4)

`POST /api/collab` from `freebuff` starts a normal turn whose user row is prefixed
`[coordination from Freebuff Desktop Civilian - not the owner]`. The reply is the model's own assistant row;
`GET /api/collab` joins the record to that turn, so the reply has one author. Freebuff's own words are the
collab row and the Freebuff-signed record files, never an assistant row.

Observed exchange (2026-12-08T22:32Z): the DeepSeek Civilian answered the coordination question in its own
words and, in the same turn, reported the false lifecycle refusal described in §1.5.

## 5. Acceptance evidence

Probe `probes/2026-12-08-ap-fb-bc-003-observability.sh`, run on the Debian host against the live model:
**22 passed, 0 failed**. Evidence: `probes/ap-fb-bc-003/` (`events.json`, `collab.json`, `turn-row.json`, …).

Two real calls in turn `t-687f8ed7bb7da74119b5c6e8`:

| seq | tool | pre | status | result | post |
|---|---|---|---|---|---|
| 1 | `sh` | "I'll run `date -u` first to read the machine's UTC clock." | held | `Tue Dec  8 22:31:28 UTC 2026` | "That returned … Now I'll run `hostname` to read the machine's name." |
| 2 | `sh` | same sentence (it is also call 1's post) | held | `cua-driver` | the model's final answer |

Probe `probes/2026-12-08-ap-fb-bc-003-refusal-check.sh`: **4 passed, 0 failed** — a quoted `>=` read is
allowed; `systemctl stop popit-basement-chat` and an unquoted redirection into the harness name are still
refused.

Source and deployment digests (local and host identical; installed binary == staged binary):

| File | sha256 |
|---|---|
| `server/posix/basement_chat_posix.cpp` | `7ef9ea7d…fe6fbe4` |
| `web/app.js` | `0e4cd229…417789b` |
| `web/index.html` | `2a10f683…545c0c2` |
| `web/sw.js` | `31b78792…e3a2dd` |
| installed `basement-chat-posix` | `749d8b78…70e64e9` |

## 6. Acceptance tests — what was and was not shown

| Test | State |
|---|---|
| AT-07 pre-call prose | **observed** for both calls |
| AT-08 post-call prose | **observed** (call 1 and the final answer) |
| AT-09 failure prose | **observed** in the collaboration turn: the model explained the false lifecycle refusal instead of being dropped |
| AT-10 authorship | **observed structurally**: `agent` on every event, harness lines carry their own codes; not tested against a page reader |
| AT-11 five consecutive calls | **not performed** — the probe used two calls |
| AT-12 unknown outcome | **implemented and recorded**, not induced; the boot path marks a running call `unknown` |
| AT-13/14 invocation chime | **implemented**; the tone path was not listened to in a browser, and the probe's `played` report exercises the endpoint, not a speaker |
| AT-15/16/17 audio failure, PWA, preferences | **not performed** in a real browser |
| AT-18 direct agent communication | **observed** — `POST /api/collab`, real reply |
| AT-19/20/22 attribution and independent connections | **observed** — the reply is a stored assistant row from the DeepSeek model; Freebuff is the collab author |
| AT-21 no user-chat relay | **observed** for this exchange |
| AT-23 durable event history | **observed** — read back without the turn id |
| AT-24 assignment persistence | covered by AP-FB-BC-002 rev 2 (`turn_resume_all`), not re-run here |
| AT-25 harness repair | **observed** for the false refusal; the continuity repair is the rev 2 record |
| AT-26 end-to-end with induced failure | **not performed** |
| AT-01–06 continuity | covered by the rev 2 probe (18/18), not re-run after this change |

## 7. Remaining limits

- The owner's phone has not loaded shell v9. The chime and the event view are implemented and served, but no
  device has played them. This is the first thing to check on the phone: reload, then send one message that
  makes two tool calls and listen for two chimes.
- AT-11 (five calls) and AT-26 (end-to-end with an induced failure) are still open.
- The event `audio` field on the two real calls is `pending`, because no page played them. The probe's
  `played` report was written by the probe itself for one event and is labelled as such.
- A turn re-run at boot can repeat a call whose event was marked `unknown`. The record says the outcome is
  not established; it does not stop the re-run.
