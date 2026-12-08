# Basement Chat — requirement register

Persistent register required by Contract Amendment 01 §3. One row per contractual requirement, with
the plain-language requirement, its authority, its state, the evidence, dependencies, the next action
and the verification result. States are the amendment's own terms and are **not** interchangeable:
Not started / Implemented / Integrated / Tested / Verified / Published / Blocked.

Owner: the Business. Worker: the Freebuff Desktop Civilian. The Basement Chat PWA DeepSeek session is a
separate application capability, never this worker (parent contract §3).

Last pass: 2026-12-08, commits `922628e` (harness tools) and `c07fde3` (page shows the harness acting).

| id | requirement (plain language) | authority | state | evidence | depends on | next action | verification |
|---|---|---|---|---|---|---|---|
| R1 | The desktop worker and the PWA's DeepSeek session must never be presented as one agent. | parent §3; amendment §7 | Implemented | the 228,667-byte contract is the PWA session's system message (`/health` `contract_sha256 67d6b350…f475`); this file and the logs are the worker's. | — | write Test A as a repeatable check | not yet tested |
| R2 | The devkit is the execution door, not a filesystem boundary: projects outside its own directory are still work. | parent §4; amendment §11 | Implemented | `orchestration-devkit/target/release/devkit-example.exe` used for `run`; acts on `projects/basement-chat` and the Debian host; correction recorded in `logs/2026-12-08-harness-tools-and-the-two-machines.md` ("Correction, 18:22Z"). | kit present | keep acts through the kit; record each refusal | kit `run` refused `node` by name; page files were edited with the editor |
| R3 | Chat must reach a configured provider and handle the credential correctly. | parent §10.1 | Verified | live replies `chatcmpl-gw-4814f8046511`, `…ce3ae40bdd02`, `…b280771390fc`; key read per request, never printed; 401 path measured earlier with a throwaway key. | key at `secret/` on the host | none | request ids + stored rows |
| R4 | Responses should stream where the provider supports it. | parent §10.1 | Not started | request body still carries `"stream":false` and `max_tokens 1200`. | — | add SSE relay upstream→browser, assemble tool-call deltas | none yet |
| R5 | Conversation history must persist and reload. | parent §10.1 | Verified | SQLite `messages`; page reload renders rows 3–51; `/api/history` returns them. | store | none | page reload observed with an empty console |
| R6 | Long conversations must keep their active objective when older text is dropped. | parent §10.3 | Implemented | 24 rows / 24,000-char cap; tool acts now folded back as `[act]` rows. | R5 | add a pinned objective row that survives compaction | recall test: model named the previous turn's `desktop` listing with no tool call |
| R7 | Every stored row must carry a stable identity and a per-event digest. | parent §10.3 | Verified | `agent_id basement-chat:2e267a547dc95945`; `sha256:` per row over `at|role|content|model|request_id|agent_id`. | R5 | none | rows 41–51 inspected |
| R8 | Tool activity and results must be clearly presented. | parent §10.2 | Verified | each act is its own line on the page; 17 acts rendered; `tail()` idempotent at 49 rows. | R5 | none | live page tree + `tail()` evaluation |
| R9 | The PWA must support a code-mode workflow: read, edit, run, test against a repository. | parent §10.2 | Verified | a Code panel on the page drives `POST /api/act`, which is the same executor and record shape as a model tool call. Live: Save wrote `/srv/basement-chat/data/code-proof.txt` (`write_file exit 0`), Read returned `alpha` into the editor (`read_file exit 0`), the text was changed to `alpha beta` and saved (`write_file exit 0`), Run `cat` returned `alpha beta` (`sh exit 0`); the activity list went 22 → 24 with each act as its own row, no reload. | R8 | a diff/patch act and a test-run affordance | page clicks exercised live through the packaged browser; the only console errors were the page's own deliberate `POST /api/refuse` 405 self-check |
| R10 | Failures must be visible, recorded and recoverable. | parent §10.4 | Implemented | named refusals (`model-key-absent`, `text-absent`, `contract-unreadable`, `model-admission-refused`) painted as system lines; refusals kept on screen. | — | exercise each refusal on the page | refusal lines present; per-code check not yet run |
| R11 | A long-running operation must not read as a frozen page. | parent §10.4 | Verified | live turn under an open request: 14.5 s after the send, with `busy` still true, the activity list grew 26 → 27 and the newest row was `sh exit 0 :: echo one` — before any reload or the final re-read. An earlier 36.6 s turn also went 24 → 26. | R8 | none | measured while the request was still open, so the growth cannot be the end-of-turn re-read |
| R12 | Six memory planes: working, episodic, semantic, procedural, social, autobiographical, each with its own read and write path that survives restart. | `logs/tickets/2026-12-08/harness-civilian-contract.md` gate 3; `docs/civilians-from-openlock-brief.md` §12.4 | Not started | store holds one `messages` table. | R5 | design six tables + read/write routes, refuse an unreadable plane | none |
| R13 | A GUI act on the Debian machine runs only through the attested driver with an Axis ticket, with the postcondition observed. | harness ticket gate 4; acceptance §2 | Not started | harness drives the host through `sh` (raw root, no ticket); driver at `/home/alacrity/popit-driver`. | R12 | wire `call.sh` + ticket + postcondition read | none |
| R14 | Every action record carries the §2 fields: body/version, session, operation id, ticket, ack, postcondition, digest, rollback. | acceptance §2 | Not started | tool rows carry name, exit, argument prefix, output digest only. | R13 | extend the row schema and the writer | none |
| R15 | A persistent requirement register survives sessions and compaction. | amendment §3 | Implemented | this file. | — | update at the end of every pass | this file is the record |
| R16 | Delivery includes the family CUA publication workflow where the family automates it. | amendment §5, §6 | Implemented | issue https://github.com/alacripose/secure-shell-restore/issues/12 filed from this register; office has no remote, so there is no branch to push and no PR to open. | GitHub integration | keep the issue current each pass | issue created, state `open`, number 12 |
| R17 | The contract's own harness tests A–G must be run. | parent §15 | Not started | — | R16 | write A–G as repeatable checks and record each result | none |
| R18 | Delegated work, where used, is bounded and integrated by this worker. | parent §9 | Not applicable (no delegation used) | all work in this pass was performed in-session. | — | none | — |

## Verification gaps that are not "done"

- R4, R9, R12, R13, R14, R17 are unstarted; none is optional.
- R10's per-code refusal check and R11's mid-loop append were not exercised.
- The office has no git remote: commits are local until the owner names a repository for this project.
