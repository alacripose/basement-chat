# Decision — R12, six memory planes

Recorded under the Civilian Doctrine and Legal Reasoning Contract §4 (nine fields) and §8 (correction).
Worker: the Freebuff Desktop Civilian. Date: 2026-12-08.

## 1. Proposed action

Name the six memory planes in the harness's own SQLite store — working, episodic, semantic, procedural,
social, autobiographical — each with its own table, its own read path and its own write path, persisting
across a service restart; and have a delivered chat turn write the planes as well as the message list.

## 2. Authority

- `contract/civilian-contract.md` §3.2 row `memory-episodic` and §3 item 3: *"Working, episodic, semantic,
  procedural, social and autobiographical memory are named and absent. Nothing a lane does today is
  remembered as an episode with participants and an outcome."*
- Parent contract §10.3 (the conversation keeps its continuity) and this project's R12 row.
- Civilian Doctrine and Legal Reasoning Contract §2 (identify authority) and §4 (analysis before acting).

## 3. Obligation

R12 states the requirement as six planes, each with its own read and write path that survives restart. It
does not ask for a retrieval model, embeddings, or a UI; it asks that the planes exist as separate stores.

## 4. Evidence

- The register's R12 row cited `logs/tickets/2026-12-08/harness-civilian-contract.md` gate 3 and
  `docs/civilians-from-openlock-brief.md` §12.4. **Neither path exists in this project** — `logs/tickets/`
  is absent, there is no `docs/`, and `tickets/T-BASEMENT-0002.md` contains no gate 3. The citation was
  wrong, not merely stale.
- The real authority is present: `contract/civilian-contract.md` lines 2160 and 2188 carry the plane names
  and the sentence quoted above.
- Before this pass the store held one `messages` table (measured: `sqlite_master` listed only `messages`,
  `identity`, `meta`).

## 5. Doctrine

- §3: an internal project register is family doctrine, not statute; the contract text is the higher
  authority, so where a register citation disagrees with the contract, the contract controls.
- §5: I may not widen or narrow a requirement to suit a convenient shape. Six planes means six stores, not
  one table with a `plane` column — the requirement names separate read and write paths.
- §8: a defective decision is corrected on the record, with the original preserved.

## 6. Application

The citation defect does not change the requirement: the contract itself names the six planes and their
absence, so R12 remains authorized and its content is unchanged. Implementing six tables with a
`plane_<name>` naming rule satisfies "its own read and write path"; a shared table with a discriminator
would not, and was rejected for that reason.

## 7. Determination

**Authorized and required.** Implemented as six tables. The register citation is corrected in place with
the original text kept visible (see R12's row).

## 8. Consequence

`plane_working`, `plane_episodic` (with `outcome`, the "how it turned out" the contract names),
`plane_semantic`, `plane_procedural`, `plane_social`, `plane_autobiographical`. Routes: `POST /api/plane`
and `GET /api/plane/<name>`, with `plane-unknown` refusing an unknown name and listing the six. A delivered
turn writes `working/objective` and `episodic/<upstream request id>` with the reply as its outcome.

## 9. Record

This file; the register row R12; `logs/2026-12-08-memory-planes.md`; commit on
`fix/basement-chat-user-input`. Measured after deployment: six rows written from the page, each answered
`200` with its own digest; a service restart followed; all six still read back with the same digests; a live
turn then added `working/objective` (`sha256:8edafb4c…`) and `episodic/chatcmpl-gw-ce79361e39a8`
(outcome `plane-check`).

## Not decided here, and why

Whether a plane should have a retrieval policy (how many rows, which rows) is not in R12's text; the read
path returns the most recent 50 and nothing more is claimed. The `plane-unwritable` refusal exists in code
but was not exercised, because the store answered every write; that is a gap, not a pass.
