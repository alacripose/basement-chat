# 2026-12-08 — the harness acts: tools on the Debian host, and a way back to the Windows drives

Owner, verbatim: *"You still have given my deepseek agent harness zero fucking tools which is against the
family doctrine. That harness is supposed to provide the entire debian machine raw"*, then *"It must be able to
edit the harness in it's entirety"*, then *"It must be able to communicate back with my windows machine to do
work on my drives."*

## Tools the harness now has

Sent with every request in `tools`, executed by the server as root on the Debian host, one row per call:

| Tool | What it does | Bound |
|---|---|---|
| `sh` | `timeout 60 sh -lc '<command>' 2>&1` — the whole machine: packages, services, files, git, builds | 60 s, 6000 bytes of output |
| `read_file` | reads any text file on the host | — |
| `write_file` | writes any file, creating its parent | — |
| `desktop` | `ssh -p 2222 … root@127.0.0.1 '<command>'` — the owner's Windows machine | 8 s connect, 60 s run |

The model may take up to **6 rounds** of tool calls per page request; every call is stored as a `tool` row
carrying `name exit <code> :: arguments :: sha256:<digest of the output>`.

## Proof 1 — the machine, raw

> prompt: *"Use your sh tool to run: hostname; uname -r; systemctl is-active popit-basement-chat. Then use
> write_file to write /srv/basement-chat/tool-proof.txt …"*

Reply: `cua-driver` / `6.12.115+deb13.1-amd64`. File on disk:

```
cua-driver
6.12.115+deb13.1-amd64
```

Rows 17–19 are the three calls, all `exit 0`, each with its own digest. The model also said, unprompted:
*"my previous reply said no tools were available, and that was wrong — sh, read_file and write_file were in
this request the whole time"*.

## Proof 2 — it edits itself

> prompt: *"Edit yourself: … write /srv/basement-chat/server/posix/SELF-EDIT-PROOF.md …"*

The model measured `basement_chat_posix.cpp` at **1286 lines / 58,534 bytes**, quoted its real last three lines
(`std::thread(serve_connection, connection).detach();` …), wrote the file with `write_file` into its own source
directory and read it back. Rows: `write_file exit 0 :: /srv/basement-chat/server/posix/SELF-EDIT-PROOF.md`,
`read_file exit 0` on the same path.

## Proof 3 — the Windows machine

Debian cannot reach the desktop directly: no ICMP answer from 192.168.0.2, and ports 22/445/5985 refused. So the
desktop's own transport was extended rather than replaced:

1. WSL installs and starts `openssh-server` on **port 2222** (it had none).
2. The Debian host generates `/root/.ssh/desktop_ed25519`; its public half is in WSL's
   `/root/.ssh/authorized_keys`.
3. WSL opens `ssh -f -N -R 2222:127.0.0.1:2222 root@<debian>` — the Debian host now has WSL's sshd on its own
   loopback.
4. The harness's `desktop` tool runs commands through it.

Measured: `ssh -p 2222 … 'hostname; ls /mnt/f | head -3'` → `DESKTOP-1PSLSA3`, `$RECYCLE.BIN`,
`agent_god_build`, `ala-cities-target`.
Through the harness: `desktop exit 0 :: hostname; ls /mnt/f/Documents | head -5; ls /mnt/f/Documents/systems_orchestration_manager | head -5`
→ `DESKTOP-1PSLSA3`; `005_png_a214556.png … 10876_autosave.blend`; `AGENTS-INDEX.md, AGENTS.md, docs,
evidence, gater-state.json`.

## The tunnel is not yet surviving a reboot

`deploy/desktop-bridge.sh` re-opens it (`sh desktop-bridge.sh <debian-host>`, idempotent, run in WSL as root).
Nothing schedules it yet — after a Windows restart the `desktop` tool refuses with ssh's connect error until the
script is run. That is the one piece of this that is not automatic, and it is named here rather than implied.

## Files

- `server/posix/basement_chat_posix.cpp` — tools, the 6-round loop, the JSON reader, `sh`/`read_file`/`write_file`/`desktop`
- `deploy/desktop-bridge.sh` — the kept tunnel script
- Debian: `/srv/basement-chat/basement-chat-posix`, unit `popit-basement-chat.service`, store `data/chat.db`
