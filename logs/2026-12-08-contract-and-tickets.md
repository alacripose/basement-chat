# 2026-12-08 — the harness carries the civilian contract, and today's work becomes tickets

Measured on the Debian host and in this office. Every value below was read, not recalled.

## The gist, fetched

- `https://gist.github.com/birep/bb865b2799d3f86d55fde62d7911afbb` → raw `10,250 bytes / 129 lines`,
  sha256 `4f94db0285b3905b201250fd84bf1df88824e6ed69b26076d910746c356f5011`
- kept at `projects/basement-chat/contract/references/gist-llm-ui-smells.md`; the HTML copy is beside it
  (`354,188 bytes`, sha256 `e17f2335604c58236e560fafa5332d549a1cf0725c644175c1182e1c5ccd378c`)
- structure: §1 Motivated Move, §2 why LLMs emit slop, §3 Smells 1–8, §4 the seven-row checklist, §5 summary rule

## The contract the harness is given

- assembled by `projects/basement-chat/deploy/build-contract.sh` from 8 registers, each carried whole with its
  own sha256: the office `AGENTS.md`, `family-development-policy.md`, `FAMILY-PROJECT-AUDIT.md`,
  `FAMILY-FIXTURE-COVERAGE.md`, `civilians-from-openlock-brief.md`, the Debian `cua-devkit` AGENTS, the
  `popit-driver` AGENTS and `SECURE-SHELL-V2-CUA-CIVILIAN-ACCEPTANCE.md`
- `228,667 bytes`, sha256 `67d6b350bb5fc17429941520da9ac7a467df1416b28bf8b3b5083aea0bc9f475`
- `/health` after the build: `{"held":true,…, "agent":"basement-chat:2e267a547dc95945",
  "contract_sha256":"67d6b350…f475","contract_bytes":228667}`
- a contract path that cannot be read is now refused by name (`contract-unreadable`) instead of starting a
  service that answers with no contract

## The proof that it reaches the model

`curl -sk -X POST https://127.0.0.1:8443/api/chat -d '{"text":"From the system contract in this request, quote exactly the Header digest line …"}'`

The model answered, verbatim:

> `**Header digest:** blake3:c607201fd7a75e55d12ed2e5a114527cc313b44ca8bf0aa0aeee6718608fabf4`

and named all 8 source paths. Upstream `api.tokenrouter.com`, model `deepseek/deepseek-v4.1-flash-1017-free`,
request `chatcmpl-gw-ff1c0b6edd3f`. Stored as rows 13/14, both carrying
`agent_id = basement-chat:2e267a547dc95945` and a `sha256:` event digest.

## Commit

`6df0a6c` — "Carry the civilian contract whole to the basement chat harness", branch
`fix/basement-chat-user-input`. Files: the generator, the contract, the 3 fetched sources, the 2 gist copies,
the server change.

## Tickets opened under the 2026-12-01 ruling

| Ticket | Repository | What it carries |
|---|---|---|
| https://github.com/alacripose/secure-shell-restore/issues/11 | secure-shell-restore | the harness civilian contract: §1–§3, §7.4, §8 CGA rows and §9 metrics copied verbatim; 10 gates; 3 open questions |
| https://github.com/alacripose/hero-retarget-workbench/issues/4 | hero-retarget-workbench | the forge gate as measured today: 6 failing rows, 71 addon refusals, 4 skipped probes, `1 passed, 4 skipped, 1 failed` |
| https://github.com/alacripose/deadlock-classic/issues/21 | deadlock-classic | landing writer: 11 rules held against the gist; Smell 8 and the fingernail notch missing; no per-rule gist anchor |
| https://github.com/alacripose/deadlock-classic/issues/20#issuecomment-7515568070 | deadlock-classic | cross-reference: the browser inherits the smell register, so its surface gate is "generated *and* S1–S13" |

## Repo ownership, measured

`git remote -v`: office = no remote; `civilian-restore` = no remote; `secure_shell_v2` = secure-shell-restore;
`deadlock-model-forge` = hero-retarget-workbench; `deadlock-classic` = deadlock-classic.
`grep -rIl 'basement-chat'` over four checkouts = 0 files, so no repository already owns the harness.
