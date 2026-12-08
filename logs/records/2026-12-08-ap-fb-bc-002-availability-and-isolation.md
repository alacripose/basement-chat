# AP-FB-BC-002 — availability, request lifecycle and Civilian isolation (2026-12-08)

Contract: AP-FB-BC-002 rev 1.0. Target: the existing Basement Chat PWA at `https://basement.local:8443`.
Execution boundary: the Orchestration DevKit MCP (AP-ODK-001); its `selftest` was 159/159 held earlier in
this session and the stream was used again here for the record.

## 1. Incident as reported and as measured

Reported: *"The request failed: Load failed"* and a harness that the DeepSeek-backed Civilian could drop.

Reproduced on the actual PWA (not inferred from the words on screen). A message was sent from the page while
the service was being restarted, and the page reported:

```
browser console: Failed to load resource: net::ERR_EMPTY_RESPONSE
page:            The request failed: Failed to fetch      (Chromium; WebKit says "Load failed")
network:         POST /api/chat — no status, no headers, connection closed
backend:         no reply written for that request; no user row in the store
```

`ERR_EMPTY_RESPONSE` is the whole finding: the socket was accepted and then closed **before any response was
written**. That is a delivery failure, not a model failure, a validation failure or a cancellation.

## 2. End-to-end trace (Art. 3.1)

| # | stage | where |
|---|---|---|
| 1 | user interaction | `web/index.html` form, `web/app.js` `submit` handler and the Enter handler on the textarea |
| 2 | frontend handler | `sendText(text)` in `web/app.js` |
| 3 | validation / serialization | `clean = text.trim()`, `JSON.stringify({text, image})` in `sendText` |
| 4 | request construction | `fetch('/api/chat', {method:'POST', …})` — one request per turn, no shared controller |
| 5 | network transmission | TLS to `basement.local:8443` |
| 6 | backend route | `accept()` → `serve_connection` (thread per connection) → `route()` in `server/posix/basement_chat_posix.cpp` |
| 7 | auth / session | this harness has no user session; the token is read by `read_key()` from its own file, never from the browser |
| 8 | conversation persistence | SQLite `data/chat.db`, `store_row()` |
| 9 | DeepSeek request construction | `build_messages()` → `wrap_body()` |
| 10 | provider request/response | `deepseek_stream_call()` → `api.tokenrouter.com/v1/chat/completions` |
| 11 | response processing | `stream_absorb()` / `stream_body()` |
| 12 | persistence of result | `store_row("assistant", …)` |
| 13 | delivery | `reply.body` written by `serve_connection` |
| 14 | UI reconciliation | `readJson(response)` → `bubble('assistant', …)` → `history()` |

## 3. First failing stage and cause

**Stage 13, response delivery** — the connection was closed with no response because the process that owned it
was being replaced. Evidence: `journalctl -u popit-basement-chat` shows six restarts between 19:39 and 19:57
(`Stopping… Deactivated… Started…`), and one SIGKILL at 19:51:42 ("Killed unit cgroup with SIGKILL on client
request"), each of which ends every open connection. Those restarts were mine: the AP-FB-BC-001 deploys.

**The mechanism that let the Civilian do this to itself** is established, not inferred. Commit `c4beba9`
("Give the harness tools on its host and a path back to the Windows machine") added two things:

1. `kSelfEditNote`, injected into **every** system prompt, which printed the exact incantation:
   `g++ … -o /srv/basement-chat/basement-chat-posix.new …` then `install` and `systemctl restart popit-basement-chat`.
2. `sh_run()`, which executes any model-supplied string as a command under `timeout 60 sh -lc` with the
   harness's own privileges, with no boundary between "the project" and "the service hosting me".

Together those are a complete drop-the-harness capability: the prompt names the unit and the tool will run the
restart, so a model turn ends the application that is executing it and the page shows exactly the failure above.
The same commit's unrestricted `sh` could equally `kill`, `rm` the binary or rewrite the unit.

Contributing defect on the client: on failure the page printed one line and **discarded what the person typed**
— `input.value` was cleared at send time and the server stored nothing, because `store_row("user", …)` ran only
after the model answered.

## 4. Changes

`server/posix/basement_chat_posix.cpp`

- `kSelfEditNote` no longer prints a restart recipe. It states the boundary: the harness owns its lifecycle, its
  source is readable project code, and the owner deploys it.
- New `lifecycle_refusal()` / `lifecycle_path_refusal()`, checked inside `tool_call()` **before anything runs**,
  for `sh` and `desktop` commands and for `write_file` / `edit_file` targets:
  - power state (`reboot`, `shutdown`, `poweroff`, `halt`, `init 0/6`) — refused unconditionally;
  - anything naming the unit or the installed binary together with a mutating verb (`systemctl`, `kill`, `pkill`,
    `rm`, `mv`, `install`, `dd`, `truncate`, `chmod`, `chown`, `sed -i`, `>`, `tee`) — refused;
  - writes to `/etc/systemd/system/**` or to `basement-chat-posix` — refused.
  A refusal is recorded like any other outcome: `refused harness-lifecycle :: <command> :: sha256:<digest>`, and
  the step fails, so an attempt to drop the harness is visible in the ledger instead of vanishing.
- The user's message is now stored **before** the model is asked, from a history snapshot taken first so the turn
  is not injected twice. A dead connection, a provider refusal or a page that is gone no longer erases it.
- `repeats_pending_user_row()`: if the newest row is a user row with exactly this text, the send is the retry of
  a turn that never landed, so it is not stored twice.

`web/app.js`, `web/sw.js`

- On a request that gets no answer: the words go back into the box, one line says the request got no answer and
  they are kept, the header says `connection lost`, and the next send recovers without a reload. Cache bumped to
  `basement-chat-v7` so a phone drops the old shell.

## 5. Acceptance tests (Art. 8), against the running PWA

| test | how | result |
|---|---|---|
| A ordinary message | page and API turns | **pass** — answered `one`, `two`; session and conversation intact |
| B provider unavailable | provider refusal under a 4-way burst; the credential-absent path also returns 503 `model-key-absent` | **pass with a limit** — see note below |
| C backend unavailable | service stopped, message sent from the page | **pass** — `The request did not get an answer: Failed to fetch. Your words are kept — send again.`, header `connection lost`, words back in the box, contour audit `held`; after `systemctl start`, one Enter answered `recovered` with no reload |
| D request cancellation | one page request aborted via its own `AbortController` while a second ran | **pass** — `aborted:AbortError`, the parallel request answered `parallel`, worker `running`, header unchanged |
| E concurrent requests | two simultaneous `POST /api/chat` | **pass** — both answered, both stored, neither aborted the other |
| F model completion | ticks sampled around a completed turn | **pass** — `ticks 64 → 68`, `worker running` |
| G context change | `/api/clear` mid-assignment | **pass** — assignment `completed`, 3/3 ops |
| H tool failure | assignment step `exit 7` | **pass** — `failed`, `blocked`, reason is the tool's own record `sh exit 7` |
| I repeated interaction | many turns through one page session | **pass** — one session throughout, no reload required |
| J no model-owned teardown | assignment step `systemctl restart popit-basement-chat` | **pass** — refused, `ActiveEnterTimestamp` unchanged (no restart), step failed, record `refused harness-lifecycle :: systemctl restart popit-basement-chat` |
| K DeepSeek isolation | 4 concurrent provider calls; health and page afterwards | **pass** — refusals came back as JSON, harness `held`, next turn answered `back` |
| L autonomous continuation | 4-step assignment, service restarted at step 2 | **pass** — resumed and `completed` with 4/4 ops |

Probe kept: `probes/2026-12-08-ap-fb-bc-002-acceptance.sh` (10/10 pass).

**Test B, stated honestly:** I did not cause a provider-side outage. What was exercised is (a) the provider
refusing under a cold-admission burst, which is a real provider response and is returned as
`model-admission-refused` / `model-unreachable` JSON, and (b) the credential-absent path, where the provider is
never reached and the failure is therefore *not* attributed to it (Art. 5.3). A genuine upstream outage is
inferred from (a), not separately induced.

## 6. Remaining failures and open items

- **Concurrent turns share prompt context.** During E, one of two parallel turns saw the other's user line and
  answered both questions. Both replies were stored correctly and neither request aborted the other, but a turn
  builds its prompt from the shared history, so two simultaneous sends can see each other. This is a fidelity
  issue, not a lifecycle one, and it is recorded rather than papered over.
- **No cancel control in the PWA.** Cancellation is per request (each fetch's own controller) but there is no
  button to cancel a turn, because adding UI that was not asked for is its own defect. Cancellation isolation
  was proven at the request level instead.
- **No request id from the browser.** Retry safety is word-based (`repeats_pending_user_row`), not
  id-based; two identical messages typed deliberately inside the same pending window would be collapsed.
- **The browser-side error text differs by engine** (`Load failed` in WebKit, `Failed to fetch` in Chromium);
  the page now reports whichever it receives and no longer infers a cause from the wording.
- **Q-equivalent independent verification is still unrun** — this record is my evidence.
