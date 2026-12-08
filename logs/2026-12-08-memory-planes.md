# 2026-12-08 — six memory planes (R12)

## What was built

Six tables in `/srv/basement-chat/data/chat.db`, one per plane the contract names, each with its own key
space and its own digest:

| plane | table | extra column |
|---|---|---|
| working | `plane_working` | — |
| episodic | `plane_episodic` | `outcome` (what happened, and how it turned out) |
| semantic | `plane_semantic` | — |
| procedural | `plane_procedural` | — |
| social | `plane_social` | — |
| autobiographical | `plane_autobiographical` | — |

Routes: `POST /api/plane` `{plane, key, body, outcome?}` → row + `sha256` digest; `GET /api/plane/<name>` →
`{plane, rows}` newest 50. `plane-unknown` (404) names the plane and lists the six, so a typo cannot read as
an empty memory. A delivered chat turn now also writes `working/objective` (the person's text) and
`episodic/<request id>` (text, with the reply as outcome).

## Measured

- Page `POST` ×6: all `200`, digests `sha256:181a2a80…` (working), `02b7eed6…` (episodic), `f621f1b0…`
  (semantic), `b1279e9f…` (procedural), `af7ada54…` (social), `8cbff714…` (autobiographical).
- `GET /api/plane/episodic2` → `404 plane-unknown` naming the six.
- **Restart:** `systemctl restart popit-basement-chat` → `active`; all six read back with the same digests
  and bodies; `sqlite3` row counts `1|1|1|1|1|1`.
- **Write-through:** a live turn wrote `working/objective` = `Reply with exactly: plane-check`
  (`sha256:8edafb4c…`) and `episodic/chatcmpl-gw-ce79361e39a8` outcome `plane-check` (`sha256:d396ff4a…`),
  beside message rows 76/77.

## Two errors of mine, kept

1. **A register citation to files that do not exist.** R12's authority read `logs/tickets/…/harness-civilian-contract.md`
   gate 3 and `docs/civilians-from-openlock-brief.md` §12.4; neither path is in this project and the ticket
   has no gate 3. Corrected in the register with the original left visible, and analysed in
   `decisions/2026-12-08-r12-memory-planes.md` under the new doctrine contract §8.
2. **A bad test, reported as a server refusal.** My first six `curl` writes all answered `plane-absent`, and
   I nearly recorded a server defect. The cause was the WSL→ssh argument path emptying `$p`, so the body
   carried `"plane":""`. The same fault produced the empty `printf "%s "` output. Re-run from the page, all
   six writes returned `200`. The refusal was real; the fault was mine.

## Not exercised

`plane-unwritable` (the store never refused a write) and any retrieval policy beyond "newest 50". Neither is
claimed.
