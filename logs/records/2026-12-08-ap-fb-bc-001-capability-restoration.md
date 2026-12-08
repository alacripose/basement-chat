# AP-FB-BC-001 — capability restoration record (2026-12-08)

Contract: AP-FB-BC-001 rev 1.0, *Basement Chat Harness Capability Restoration and Unrequested Restriction Removal*.
Target: `projects/basement-chat`. Worker: the Freebuff Desktop Civilian. Execution interface: the family
Orchestration DevKit, over its actual MCP surface.

## 1. DevKit inventory and self-test (Art. 6.1–6.2)

`.mcp.json` names nine tools — `contour, stack, selftest, audit, judge, say, transcript, pad, world` — on a
newline-framed NDJSON stream at `127.0.0.1:8742`, plain loopback with signed frames. The stream was **not
listening** when the assignment began (`netstat` on 8742 returned nothing), so the DevKit's own documented
command was started: `devkit-example stream 8742 30000`. Its banner:

```
streaming surface on 127.0.0.1:8742 (plain-loopback, not tls: frames are signed but the channel is not
encrypted; signed frames; ttl 30000ms)
```

`selftest` over that surface: `{"held":159,"total":159,"refused":0}`, sequence 1, frame digest
`blake3:eb55adfc494324746554a3386ac1a6c90a6833651a7930d515172a60d6943d4a`.

## 2. Representative operations (Art. 6.3–6.4)

Captured frames are kept: `probes/mcp-6.3.ndjson` (audit, contour, say-refusal, transcript, pad-write,
pad-read) and `probes/mcp-pad.ndjson` (pad insert, pad read, say, transcript).

| operation | result | digest |
|---|---|---|
| audit | held, schema `popit…` | `blake3:8c20ee20…` |
| contour | roles enumerated | `blake3:b3ce4855…` |
| pad **insert** `notepad` | `held: true`, sequence 1, 233 bytes, pad digest `blake3:fc77446f…` | `blake3:aff36044…` |
| pad **read** | `operations: 1`, `text: "AP-FB-BC-001 capability restoration"`, `authors: ["freebuff"]` | `blake3:bc74ba2f…` |
| say (first attempt, no `from`) | **refused**: `message-without-a-sender` — a bubble with no name is not attributable | `blake3:ffd0f365…` |
| say (with `from`) | `held: true`, 221 bytes, at_ms | `blake3:9b70d3f5…` |
| transcript | 21 lines, all shown | `blake3:e226afe4…` |
| selftest | 159/159 held | `blake3:eb55adfc…` |

The first `say` and the first `pad` were genuine refusals of my calling convention, not of the work: `say`
requires `from` and `body`; `pad` requires `pad`, `from` and `kind`. They are kept in the evidence rather than
edited out.

## 3. Restriction origin (Art. 3, Art. 6.6)

Traced from the page inward. `web/app.js` builds the request with no length rule. The only enforcement was
server-side, in `handle_api_chat`, one function, before any provider call:

```
if (text.size() > 8000) {
    reply.status = 413;
    reply.body = json_error("text-too-long", "the message is over 8000 bytes");
    return reply;
}
```

- **Layer:** Basement Chat application code (`server/posix/basement_chat_posix.cpp`), before encoding, before
  the store, before the provider.
- **Measured quantity:** bytes of the trimmed UTF-8 body.
- **Affected types:** ordinary chat messages only. `/api/act`, `/api/plane` and `/api/assignment` had no such
  cap; documents did not exist at all.
- **Behaviour above the threshold:** HTTP 413 with `text-too-long`.
- **Other occurrences of the number:** none in the server or the web assets. The three `8000` values in
  `app.js` are millisecond timeouts in `soon(...)`, not message sizes.
- **Classification:** **A — application-imposed restriction.** No provider, protocol or infrastructure
  requirement asked for it; nothing in any register authorises it; the constant had no comment.

## 4. Change made (Art. 4.1, 4.2)

The check was **deleted**, not raised. No replacement ceiling was introduced: the message is stored in full
and sent in full. If the provider refuses a request, that refusal is returned with the provider's own message
and the message stays stored, so a dependency limit is reported as one instead of being pre-empted by a local
rule.

Document ingestion was added because a governing document is not a chat message (Art. 5):

- `documents` table: id, name, media type, bytes, sha256, path, status, note, created_at.
- `POST /api/document` with `{name, text}` or `{name, path}` — a path is only accepted under
  `<data>/incoming/`, anything else is refused by name.
- `GET /api/document` lists; `GET /api/document/<id>` returns identity, byte length, sha256 and the **whole**
  text read back from the stored file.
- `POST /api/chat` accepts `{"document": "<id>"}` and carries the whole document into the prompt, prefixed with
  its identity and the words "full text follows, nothing truncated". The stored file remains the authority.

## 5. Test results (Art. 6.7, Art. 10)

| Test | Condition | Result |
|---|---|---|
| A | DevKit MCP discovered and used | **pass** — nine tools, NDJSON stream, frames with digests |
| B | self-test executed, evidence kept | **pass** — 159/159 held, digest above |
| C | write, read, replace, run, record, verify | **pass with a limit** — pad insert (write), pad read (read), say (record), transcript (read), selftest (verify), audit (verify). "Replace" was exercised as a pad insert at offset 0 over an existing pad, not as `edit_file`; "run" through the DevKit was not exercised because the tool set carries no shell runner. Stated, not silently dropped |
| D | restriction source and layer identified | **pass** — one function, one constant, file and line above |
| E | authority classification with evidence | **pass** — class A, reasoning above |
| F | unauthorised 8,000-byte limit removed | **pass** — the check is gone from the source |
| G | no substitute arbitrary ceiling | **pass** — no size rule replaced it; the provider is the only limit and it is reported as the provider's |
| H | substantially larger messages | **pass** — 8,219-byte message answered `big-ok`; 204,839-byte message answered `huge-ok` (`request_id chatcmpl-gw-e76256ec1282`) |
| I | complete large governing document accepted | **pass** — AP-BC-001 rev 2.0, 37,109 bytes, ingested whole, `status: complete` |
| J | integrity: length and hash verified | **pass** — stored `sha256 3affc52a93e23c29a302c33c6d17fa51a9546e8338a37612ca8f24fd7496ef6b` equals the desktop file's `sha256sum` exactly; bytes 37,109 on both sides |
| K | no truncation, partial processing disclosed | **pass** — read-back returns 37,109 bytes and the same sha256; the row records `stored whole; nothing truncated` |
| L | retrieval after a context change | **pass** — `POST /api/clear` returned `{"cleared":true}`, then `GET /api/document/doc-3affc52a93e23c29` returned the document, 37,109 bytes, same hash |
| M | regression | **pass** — chat answered; `/api/act` ran `hostname` → `cua-driver`; `/api/history` returned rows; `/api/assignment` listed assignments; `/health` reports `worker running`; the page renders with the contour audit `held` |
| N | audit integrity | **pass** — the contour audit was not touched in this pass; `data-contour-audit` is `held` and the only contour exception remains the waiting spinner |
| O | project record | this file |
| P | GitHub evidence | commit and issue comment for this assignment |
| Q | independent verification | **not run** — no independent reviewer has checked this record against the implementation. Stated as not run |

Boundary tests around the old threshold are the 8,219-byte and 204,839-byte messages; the old rule would have
refused both with 413 and neither was refused.

## 6. Remaining constraints and open items

- **Provider context** is the real limit. A 204 KB message was accepted here; a message past the provider's
  window will be refused **by the provider**, and that refusal names it. No claim is made that any size works.
- **Ingestion is text only**, media type recorded as `text/plain`. Binary documents are not supported by this
  path, and that is a gap rather than a policy.
- **DevKit "run" and "replace" as distinct tools** were not available over the MCP surface; the operations that
  exist were used and are listed above. If AP-FB-BC-001 requires a DevKit shell runner specifically, that tool
  does not exist in this kit and the omission is recorded rather than papered over.
- **Q** remains unrun: this record is my own evidence, not an independent review.
