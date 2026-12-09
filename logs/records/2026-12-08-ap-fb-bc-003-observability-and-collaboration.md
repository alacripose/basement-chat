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
- `turnWord()` reports `generating`, `executing a tool`, `recovering`, `disconnected — retrying`. A row that
  has not changed for 150 s is reported by its evidence: `executing a tool — no result yet (Ns)` while the
  call is open, or `no row change for Ns — last update HH:MM:SS`. It does not claim the state is unknown.
  No state is shown without evidence.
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
| AT-11 five consecutive calls | **partly shown** — three consecutive calls in one turn (`t-c7104208151b3b487c`), each with its own row, prose, result and chime. Five were not run, so the five-call form stays unverified. |
| AT-12 unknown outcome | **implemented and recorded**, not induced; the boot path marks a running call `unknown` |
| AT-13/14 invocation chime | **shown** in Chromium headless (Gecko refused the certificate, §8.3): three calls produced three invocation chimes, each reported `played` to its own event id, plus two `fail` and one `done` settle chime. No one listened with ears; the page's own audit and Web Audio context state (`running`) are the evidence. |
| AT-15/16/17 audio failure, PWA, preferences | **not performed.** The page records `blocked`, `off` and `unavailable` and shows a visible line, but a blocked playback, the phone PWA and the Sound button were not exercised. |
| AT-18 direct agent communication | **observed** — `POST /api/collab`, real reply |
| AT-19/20/22 attribution and independent connections | **observed** — the reply is a stored assistant row from the DeepSeek model; Freebuff is the collab author |
| AT-21 no user-chat relay | **observed** for this exchange |
| AT-23 durable event history | **observed** — read back without the turn id |
| AT-24 assignment persistence | covered by AP-FB-BC-002 rev 2 (`turn_resume_all`), not re-run here |
| AT-25 harness repair | **observed** for the false refusal; the continuity repair is the rev 2 record |
| AT-26 end-to-end with induced failure | **partly shown** — three calls, one real `read_file` failure, a successful `sh` after it, a second real failure, the model's own failure prose, and six chimes in the browser. The recovery leg (a restart during the turn) was not induced in this run, so AT-26 stays open. |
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

## 8. Second pass, 2026-12-08 evening: the refusals removed and the failing-tool proof

### 8.1 What the owner found

The owner reported an ended turn in the chat, caused by refusals that were never asked for, and that the full
contract was not delivered. Both were true.

- Turn `t-79747567be7e1dad9a` (words: "yep everywhere where the harness drops you instead of allowing you to
  continue working is something that needs to be fixed…") ended on the sentence **"the provider returned six
  empty answers in a row"**. That sentence was written by the harness. The provider had returned 200 responses
  with no usable message, and the harness turned that into a cause nobody measured. Three other turns
  (`t-334dd8a0…`, `t-6f00dc61…`, `t-0a7651cb…`) ended on a second invented sentence: **"the free route admits
  warm requests and rejects cold ones while its engine is busy"** — for a 200 whose body was empty.
- The lifecycle refusals (`lifecycle_refusal`, `lifecycle_path_refusal`, the `kSelfEditNote` text) were added
  by this worker and never requested. They refused ordinary reads and any command naming the harness.

### 8.2 What changed

- `lifecycle_refusal` and `lifecycle_path_refusal` are deleted, with their call sites and their note. Every
  command runs. `deploy` stays as a convenience, not a boundary.
- The failure sentence now states what the provider sent: an empty answer, an unreadable message with its
  status and body head, or the transport failure itself. No invented cause.
- A message sent while a turn is running is **queued**, not dropped. Measured during this pass: the browser
  page joined the owner's live turn and its own message vanished without a word. It now says
  `turn-queued` and sends when the turn ends.
- The audio report carries `phase` (`invoke` / `settle`) and `kind` (`invoke`, `done`, `fail`, `recover`,
  `interrupt`, `unknown`), so a failed call keeps both its invocation chime and its failure chime on its own row.
- The page exposes `window.__basement` as a read-only audit of the chimes it played and the state words it
  showed, so a browser test reads the page's own record instead of a log line.

### 8.3 The failing-tool turn, end to end

Turn `t-c7104208151b3b487c`, sent through the served page in Chromium headless, `attempts = 1`, `state = done`.
One `turns` row owns all three calls; `NRestarts = 0`, `MainPID 1158155` from 22:49:38 until after the turn.

| seq | event | call id | tool | status | pre (model) | result | post (model) | audio |
|---|---|---|---|---|---|---|---|---|
| 14 | `ev-c8e93c1f67de6019` | `call_8cde05dea1af4ddba9e32484` | `read_file` | **failed** | "I'll try to read the evidence file first, since the assignment expects a real failure there…" | `cannot read /srv/basement-chat/evidence/missing-2026-12-08.txt` | "That call failed as expected — the file does not exist… I'm continuing rather than stopping." | invoke `played`, settle `played/fail` |
| 15 | `ev-c4d892e780c04f3a` | `call_fc422d7d7bed4305aa5b93ed` | `sh` | **held** | the sentence above | `ls -la /srv/basement-chat` listing | "The listing returned the office root…" | invoke `played`, settle `played/done` |
| 16 | `ev-2d6cd79eb3622d7b` | `call_0451d77dcbee47218d67e746` | `read_file` | **failed** | "The listing returned the office root… so the third call may fail as well; I'll make it anyway…" | `cannot read /srv/basement-chat/README.md` | the model's final answer naming all three outcomes | invoke `played`, settle `played/fail` |

Every row carries `agent = basement-chat-deepseek`, the redacted arguments, and the real result. The prose rows
in `messages` are `assistant` rows with `model = deepseek/deepseek-v4.1-flash-1017-free`; the harness wrote
none of them. The failed call is followed by a successful call in the same turn, and the model acknowledged the
failure in its own words before that call.

### 8.4 The browser

- **Firefox ESR 153** is installed on the host and was tried first. It refuses the served certificate:
  the certificate is `CA:TRUE` and is used as the server certificate, and `acceptInsecureCerts` does not
  bypass `MOZILLA_PKIX_ERROR_CA_CERT_USED_AS_END_ENTITY`. Evidence: `probes/ap-fb-bc-003/browser-firefox.json`
  ("insecure certificate"). Importing the same certificate as a trusted CA in the test profile did not change it.
- **Chromium 156** was installed from the host's own Debian repository (profile and logs under
  `probes/chrome-profile` and `probes/chromium.log` on that host). With certificate errors ignored for this test
  only, it loaded the served shell. Evidence: `probes/ap-fb-bc-003/browser-chromium.json`, `problems: []`.

| Check | Result |
|---|---|
| One chime per call | 3 invocation chimes, ids `ev-c8e93…`, `ev-c4d892…`, `ev-2d6cd7…` — the same three ids as the event rows |
| Each chime reported to its call | `audio = played`, `audio_kind = invoke` on all three; settle `played` with `fail`, `done`, `fail` |
| Audio engine really ran | `AudioContext.state = "running"` after the click; all six chimes `played` |
| State words | `generating` → `executing a tool` → `generating`, all on turn `t-c7104208151b3b487c` |
| No chime for a call that did not happen | six chimes, all on event ids that exist; no other id appeared |
| Truthful end state | the page left busy and showed the model name |

### 8.5 Still open after this pass

- AT-11 asks for five consecutive calls; three were shown.
- AT-15/16/17 (blocked audio, phone PWA, preference control) were not exercised.
- AT-26's recovery leg (a restart during the turn) was not induced.
- Turn `t-79747567be7e1dad9a` was retried under its own id and reached `done` with eight `sh` calls, then the
  same row was written `failed` at 22:42:38 with a real `model-response-unusable` (status 200, body started with
  a valid `chatcmpl` id but carried no readable message). Two writers on one turn row were not ruled out; that
  is an open defect, not a claim of success.
- The phone has still not loaded shell v9.
