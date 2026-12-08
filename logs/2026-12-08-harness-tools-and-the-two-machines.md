# 2026-12-08 — the harness acts on both machines, and remembers its own acts

Owner, verbatim: *"the work once again was the basement chat and wiring civilian features"*, and
*"exposing the full capabilities of the debian machine to that harness, including communicating with my
windows machine and projects, which you have not been doing"*.

The register line this work sits under, quoted rather than paraphrased (`AGENTS.md`, work surface):
*"THIS DOES NOT MEAN TO IGNORE THE REST OF THE FILE. THIS DOES NOT MEAN TO STAY CONFINED ARTIFICIALLY
WITHIN THE DEVKIT'S PROJECT DIRECTORY."* The harness lives here; its acts land on the Debian host and on
the Windows drives. Neither is out of scope because it is outside a kit directory.

## What was missing, measured before the change

| Fact | Before | How measured |
|---|---|---|
| Capability was not readable from outside | `/health` carried no tool field at all; the only evidence a tool existed was a model call | `curl -sk https://127.0.0.1:8443/health` |
| The model could not see a directory | no listing tool; `read_file` only | tool list in `kToolsJson` |
| The harness could not edit code | `write_file` rewrote a whole file; 1,300 lines through one call | tool list |
| Its own acts vanished | `build_messages` kept only `user` and `assistant` rows, so every `tool` row was dropped from context; the next request could not know what it had run | `if (role != "user" && role != "assistant") continue;` |
| Desktop output carried transport noise | the ssh client's `Warning: Permanently added ...` was merged into the model's stdout | stored tool row from the 11:47 pass |

## What the change is

`server/posix/basement_chat_posix.cpp`, six tools sent on every request and executed by the service as
root on the Debian host:

| Tool | Acts on | Bounds |
|---|---|---|
| `sh` | Debian, `timeout 60 sh -lc` | 60 s, 6,000 bytes |
| `read_file` | Debian | — |
| `write_file` | Debian, creates the parent | — |
| `list_dir` | Debian, directories marked with a trailing `/` | 6,000 bytes |
| `edit_file` | Debian, one exact-string replacement; an absent find is `text-not-present`, not a no-op | — |
| `desktop` | the owner's Windows machine, over the reverse tunnel on `127.0.0.1:2222`; drives at `/mnt/c`, `/mnt/d`, `/mnt/f` | 8 s connect, 60 s run |

Three smaller corrections, all in the same file:

- `/health` reports `tools`, read out of the same JSON that is sent upstream (`tool_names_json()` parses
  `tools_json()`), so a build cannot advertise a tool it does not send.
- A stored `tool` row is folded into the history as an assistant line prefixed `[act] `, so the next
  request knows what the harness ran and what came back. This is the continuity the harness did not have.
- `desktop` runs ssh with `-o LogLevel=ERROR`, so the host-key warning no longer lands in the model's
  answer.

## Evidence

- Source, office and host identical: `sha256 627a436e22a980ad1f54f37c3f9e5ed80a6596f84dc2466d71212419cdf7363e`
  (`server/posix/basement_chat_posix.cpp`, `/srv/basement-chat/server/posix/basement_chat_posix.cpp`).
- Installed binary: `sha256 3182143226fbfbb19d32da53bf4672f314f789a1ef025481e319f4585445dec9`,
  `popit-basement-chat.service` `active`, restarted at 18:17Z.
- `/health` after:
  `{"held":true,…,"contract_sha256":"67d6b350…f475","contract_bytes":228667,`
  `"tools":["sh","read_file","write_file","desktop","list_dir","edit_file"],"desktop_link":"up"}`
  (the contract digest is unchanged, so the system message the model gets is the same 228,667-byte
  contract as before).
- One request, both machines, rows 41–44 of `data/chat.db`:
  reply `WINDOWS: DESKTOP-1PSLSA3 — basement-chat: basement-chat.exe, basement_chat.obj, build.cmd,
  contract, data, deploy, logs, README.md, runlogs, secret, server, tickets, tools, web`
  `DEBIAN: cua-driver — active`, with `tool` rows
  `41 desktop exit 0 :: hostname; ls /mnt/f/Documents/systems_orchestration_manager/projects/basement-chat`
  and `42 sh exit 0 :: hostname; systemctl is-active popit-basement-chat`, each carrying its own
  `sha256:` output digest.
- Continuity, rows 45–46: asked with no tool available to name what the *previous* request's `desktop`
  call listed, the model answered `` `basement-chat.exe`, `basement_chat.obj`, `build.cmd` ``. That is
  the folded `[act]` row being read, not a guess.
- Write/edit/read, rows 47–51: `write_file` → `edit_file` → `read_file` on
  `/srv/basement-chat/data/tool-edit-proof.txt`; all three `exit 0`, the file on disk is `alpha gamma`,
  and three output digests are stored.
- Request ids: `chatcmpl-gw-4814f8046511` (two machines), `chatcmpl-gw-ce3ae40bdd02` (recall),
  `chatcmpl-gw-b280771390fc` (write/edit/read), all answered by `deepseek-v4.1-flash`.

## Still not built — named, not implied

The ticket `logs/tickets/2026-12-08/harness-civilian-contract.md` lists ten gates. This pass closes none
of gates 3–10, and says so rather than claiming the harness is finished:

- six memory planes (working, episodic, semantic, procedural, social, autobiographical) — the store is
  still one `messages` table plus the `[act]` rows;
- CUA through the attested Debian driver (`/home/alacrity/popit-driver/call.sh`, `envelope.py`,
  `posix_port.py`) with an Axis ticket — the harness drives the Debian host through `sh`, which is raw
  root and carries no ticket;
- the §2 per-action record fields (body/version, session id, operation id, ticket, postcondition,
  rollback reference) on tool rows — rows carry name, exit, arguments prefix, output digest only;
- catalogue, revision, cancellation and metric gates.

## Correction, 18:22Z — the devkit is orchestration-devkit, and this section was wrong

This section first said the registered door was missing because there is no `devkit/` directory. That
was wrong, and the owner named the error: *"The devkit is the Orchestration devkit for the love of god
this has never been a fucking issue"*. The devkit in this office is `orchestration-devkit`, its binary is
`orchestration-devkit/target/release/devkit-example.exe` (present, 14,584,832 bytes, 2026-12-08 03:35),
`projects/basement-chat/build.cmd` already points at it, and it is the door for acts: `read`, `list`,
`search`, `write`, `replace`, `run`, `record`, `verify`, `selftest`. It is a tool boundary, not a
filesystem boundary: its `read`/`replace`/`write` arms act on office paths, and its `run` arm is the
program door.

What remains true, and is the only part of the old text worth keeping: the prose in `docs/devkit-scope.md`
and in the 2026-12-02 `AGENTS.md` section still says `devkit/` and `devkit.dispatch.Dispatch`, which is the
older Python kit now kept as `legacy-devkit/`. That is stale prose about a path, not a missing instrument,
and it does not put any act out of scope. The mistake is kept here rather than deleted, per the family rule
that a probe and a record are never removed.

Recorded kit gap from this pass: `devkit-example run --program node` answers
`run-script-program-refused: node is neither an inspector nor a compiler nor a build artifact under the
office`, so a JavaScript syntax check has no door in the kit yet.

## Next

1. Name the six memory planes as tables with their own read/write paths in this store, and refuse a plane
   the session cannot read back.
2. Route GUI acts on the Debian display through the attested driver and an Axis ticket, so `sh` is no
   longer the only way to touch the surface.
3. Give the kit a JavaScript/TypeScript check door, since `node` is refused by the program allowlist and
the PWA is JavaScript.
