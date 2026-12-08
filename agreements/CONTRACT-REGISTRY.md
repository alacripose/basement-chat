# Contract Registry — Basement Chat

Authority: AP-BC-001 rev 2.0 §7.1–§7.8, Schedule 1 and Schedule 2.
Holder: Basement Chat PWA, `projects/basement-chat`.
Registry opened: 2026-12-08. Last entry: 2026-12-08.

A contract is registered here only when its **full text** is preserved in this project and its
content hash is recorded. Reading a contract, acknowledging it or describing it is not registration
(§7.5).

## Registered

| # | Title | Ref | Revision | Location | Bytes | sha256 | Received | Registered | Status |
|---|---|---|---|---|---|---|---|---|---|
| 1 | Basement Chat Continuous Civilian Operation and Autonomous Work Agreement | AP-BC-001 | 2.0 consolidated | `agreements/AP-BC-001-v2.0.md` | 37 109 | `3affc52a93e23c29a302c33c6d17fa51a9546e8338a37612ca8f24fd7496ef6b` | 2026-12-08 | 2026-12-08 | **proposed** — draft for adoption and legal review, not executed |
| 2 | AP-BC-001 Supplemental Schedule 4 — Family UI Contour, Native Code-Mode Integration, and Independent Audit Integrity | AP-BC-001 Sch. 4 | as issued | `agreements/AP-BC-001-schedule-4.md` | 16 387 | `ab3e8e95203d1db430e1ceb45b509cfe3ec7e6c36cdcdd48b021978f964135f4` | 2026-12-08 | 2026-12-08 | **superseded** by rev 2.0 Art. 9–10; retained as historical evidence per Sch. 2 |
| 3 | Family civilian contract (served as this session's system message) | — | as served | `contract/civilian-contract.md` | 228 667 | `67d6b350bb5fc17429941520da9ac7a467df1416b28bf8b3b5083aea0bc9f475` | in service | 2026-12-08 | **active** — `/health` reports `contract_sha256 67d6b350…f475` |
| 4 | AP-ODK-001 authority record (devkit acts and envelope) | AP-ODK-001 | 1 | `logs/authority/2026-12-08-ap-odk-001.jsonl` | 1 043 | see the dual-signature envelope in `probes/ap-odk-001-envelope.json` | 2026-12-08 | 2026-12-08 | **active** — dual-signed by two distinct keys |
| 5 | Basement Chat Harness Capability Restoration and Unrequested Restriction Removal Agreement | AP-FB-BC-001 | 1.0 | received as an execution assignment; its operative text is reproduced in `logs/records/2026-12-08-ap-fb-bc-001-capability-restoration.md` §1–§5 and its obligations are recorded there | — | — | 2026-12-08 | 2026-12-08 | **proposed** — assigned to this worker, not adopted or dated by me; the full contract text is **not yet archived in this repository** and is recorded as an outstanding registration (§7.8) |
| 6 | Basement Chat Harness Availability, Request Lifecycle, and Civilian Isolation Incident Contract | AP-FB-BC-002 | 1.0 | received as an active incident assignment; obligations and evidence in `logs/records/2026-12-08-ap-fb-bc-002-availability-and-isolation.md` | — | — | 2026-12-08 | 2026-12-08 | **proposed** — assigned to this worker, not adopted or dated by me; full contract text not archived in this repository (outstanding registration, §7.8) |
| 7 | Freebuff Desktop — Basement Chat Civilian Continuity, Observability, and Collaborative Harness Repair Agreement | AP-FB-BC-003 | 1.0 | received as a conversation turn; obligations, changes and evidence in `logs/records/2026-12-08-ap-fb-bc-003-observability-and-collaboration.md` | — | — | 2026-12-08 | 2026-12-08 | **proposed** — assigned to this worker, not adopted or dated by me; full contract text **not yet archived** in this repository (outstanding registration, §7.8) |

## Registration failures (outstanding work, §7.8)

| Document | State | Reason | Outstanding operation |
|---|---|---|---|
| AP-FB-BC-003 rev 1.0 | **full text not preserved** | it was delivered in a conversation turn and not written to this project; its obligations and evidence are in record #7 | obtain the text again from the owner and archive it verbatim under `agreements/`, then re-register. It must **not** be reconstructed from memory (§7.6) |
| AP-BC-001 Draft 1.0 (parent agreement, first revision) | **full text not preserved** | it was delivered in a conversation turn and never written to this project; only its obligations are summarised in this registry's predecessor files | obtain the text again from the owner and archive it verbatim beside rev 2.0, then re-register. It must **not** be reconstructed from memory (§7.6) |
| Schedule 1 rows marked `unresolved` below | partially discovered | the authoritative source was not found by the discovery performed in this pass | run the discovery, then fill the row with a verified identity |

## Retrospective inventory (Schedule 2, as it stands on 2026-12-08)

| Contract | Version | Full text available | Registered | Preserved in project record | In succession | Conflicts | Missing evidence |
|---|---|---|---|---|---|---|---|
| AP-BC-001 | 2.0 | yes | yes (#1) | yes | governing revision | none identified | execution particulars (Schedule 4 of rev 2.0) unfilled |
| AP-BC-001 Schedule 4 | as issued | yes | yes (#2) | yes | superseded | none — Art. 9–10 carry its provisions | none |
| AP-BC-001 | 1.0 | **no** | no | no | superseded by 2.0 | unknown until the text is recovered | the document itself |
| Family civilian contract | as served | yes | yes (#3) | yes | active system message | none identified | none |
| AP-ODK-001 | 1 | yes | yes (#4) | yes | active for devkit acts | none identified | none |
| AP-FB-BC-002 | 2.0 (corrected scope) | **no** — delivered in a conversation turn | proposed, text not archived | summarised in `logs/records/2026-12-08-ap-fb-bc-002-r2-durable-turn-and-self-repair.md` (#5) | governing revision of the rev 1.0 instrument | none identified | the full text; execution particulars |

## Schedule 1 — governing document and architecture register

| Record | Discovered identity | State |
|---|---|---|
| Family doctrine | `contract/civilian-contract.md`, 228 667 B, `sha256 67d6b350…f475` | discovered |
| Contract Registry | this file, `agreements/CONTRACT-REGISTRY.md` | discovered |
| Basement Chat project | this repository; branch `fix/basement-chat-user-input`; no git remote (`git remote -v` returns 0 lines) | discovered, **publication blocked** |
| Family UI contour | `F:/Documents/popit-shell/ui/contour.js`, `sha256 68cb4ba1…e1bf1`; the deployed copy in `web/contour.js` is byte-identical | discovered |
| Shared component catalogue | `F:/Documents/popit-shell/ui/` (bar, tray, toast, phone.css) — not yet enumerated with revisions | **unresolved** |
| Canonical application factory | not found by this pass | **unresolved** |
| Settings-controlled UI rules | not found by this pass | **unresolved** |
| MCP interface specification | `orchestration-devkit/.mcp.json` declares 10 tools; the running stream answers **19** and refuses `initialize`/`tools/list` on the stream (method is the tool name). NDJSON line protocol on `127.0.0.1:8742`, `{stream:true, client, method, params}`. Measured 2026-12-08 in `probes/mcp-r2/summary.json` | discovered, declaration narrower than the binary |
| Audit specification | `web/contour.js` `auditSurfaces()` + `web/contour-audit.js`; refusals recorded at `POST /api/refuse`, read at `GET /api/refuse` | discovered |
| Assignment persistence | `assignments`, `assignment_steps` and `assignment_ops` in `data/chat.db`, worked by `assignment_worker_loop` and resumed at boot | **resolved** 2026-12-08 — the worker ticks, a failed step blocks honestly, and a restart resumes pending steps |
| Tool-call event record | `events` in `data/chat.db`; written by `event_begin` before the operation, settled by `event_settle`, read at `GET /api/events?turn=&after=`; audio state at `POST /api/event/<id>/audio` | **resolved** 2026-12-08 — 22/22 in `probes/2026-12-08-ap-fb-bc-003-observability.sh`, with the model's own pre- and post-call prose on both real calls |
| Collaboration interface | `POST /api/collab` (`from: freebuff` only) starts a turn marked with its author; `GET /api/collab[/<id>]` joins the record to that turn, so the reply has one author | **resolved** 2026-12-08 — the DeepSeek Civilian answered a coordination message in its own words and reported a real harness defect in the same turn |
| Turn persistence | `turns` in `data/chat.db`; `POST /api/chat` accepts a turn id, `GET /api/turn/<id>` follows it, `turn_resume_all` re-runs an interrupted turn at boot | **resolved** 2026-12-08 — 18/18 in `probes/2026-12-08-ap-fb-bc-002-r2-durable-turn.sh` |
| GitHub recording precedent | `alacripose/secure-shell-restore` issue #12 (comments 7527204739, 7527368109, 7527515825, 7527687984, 7528016299) | discovered |

Completion rule (§Schedule 1): a row is complete only when its identity is verified. Four rows are
`unresolved` and stay explicitly unresolved until discovery is performed.

## Evidence of registration

- AP-FB-BC-003 probe: `probes/2026-12-08-ap-fb-bc-003-observability.sh` — **22 passed, 0 failed** on
  2026-12-08 against the live model; rows in `probes/ap-fb-bc-003/`. The two real calls carry the model's
  own pre- and post-call prose, and the coordination message was answered by the DeepSeek Civilian.
- AP-FB-BC-003 lifecycle probe: `probes/2026-12-08-ap-fb-bc-003-refusal-check.sh` — **4 passed, 0 failed**;
  output in `probes/ap-fb-bc-003/refusal-check.txt`. This probe was written while the refusals still existed.
  The owner ruled on 2026-12-08 that those refusals were never asked for, and they are now deleted: the probe
  records a boundary that no longer applies and is kept only as the evidence of that pass.
- AP-FB-BC-003 failing-tool proof: turn `t-c7104208151b3b487c`, three calls in one `turns` row
  (`read_file` failed, `sh` held, `read_file` failed), each with the model's own pre- and post-call prose,
  its arguments and its real result; audio `played` on every invocation and `played/fail`, `played/done`,
  `played/fail` on its settle. `NRestarts = 0`, one `MainPID` throughout. Record §8.3.
- AP-FB-BC-003 browser proof: `probes/2026-12-08-ap-fb-bc-003-browser-chromium.mjs` via
  `…-browser-chromium.sh` on the host — Chromium 156, `problems: []`, three invocation chimes on the same three
  event ids, two `fail` and one `done` settle chime, state words `generating` / `executing a tool`,
  `AudioContext.state = "running"`. Evidence `probes/ap-fb-bc-003/browser-chromium.json`.
- AP-FB-BC-003 browser attempt, refused: the host's Firefox ESR 153 cannot load the served certificate — it is
  `CA:TRUE` and used as the server certificate, which Firefox rejects and `acceptInsecureCerts` does not bypass.
  Evidence `probes/ap-fb-bc-003/browser-firefox.json` ("insecure certificate").
- Deployed digests: `basement_chat_posix.cpp 7ef9ea7d…fe6fbe4`, `app.js 0e4cd229…417789b`,
  `index.html 2a10f683…545c0c2`, `sw.js 31b78792…e3a2dd`, installed `basement-chat-posix 749d8b78…70e64e9`;
  local and host sources are identical and the installed binary equals the staged binary.
- Text written: `agreements/AP-BC-001-v2.0.md`, `agreements/AP-BC-001-schedule-4.md`.
- Hashes computed in this project and recorded above.
- Commit: the commit that carries this file (see `git log -- agreements/`).
- GitHub: issue #12 comments recording the registration and the inventory state.
- **Registration failure, 2026-12-08:** the rev 2.0 evidence comment for AP-FB-BC-002 could not be posted to
  `alacripose/secure-shell-restore#12` — the integration returned **403** on `GITHUB_CREATE_AN_ISSUE_COMMENT`
  (the issue is open and unlocked, so this is a token/permission refusal, not a missing issue). The evidence is
  preserved in this registry, in `logs/records/2026-12-08-ap-fb-bc-002-r2-durable-turn-and-self-repair.md` and in
  `probes/mcp-r2/`, and the publication stays outstanding until write access to that repository is restored.
