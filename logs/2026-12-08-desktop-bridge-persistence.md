# 2026-12-08 — the desktop bridge heals itself (kill tests, digests, what still needs hands)

Continues `2026-12-08-tools-and-desktop-bridge.md`, which recorded the bridge working only until the
next restart. This entry records what changed and what was measured against it.

## What changed

| Piece | Where | State |
|---|---|---|
| `desktop-bridge-supervisor.sh` | WSL `/root/` | `flock` single instance; starts `sshd` when 2222 is unbound; loops the reverse tunnel with `ServerAliveInterval=15 ServerAliveCountMax=3`; restarts it 5 s after any exit |
| `desktop-bridge-ensure.sh` | WSL `/root/` | pidfile-based idempotent start; `mkdir -p /run/sshd` (without it, a fresh WSL boot left sshd unable to start: measured `sshd failed to start`) |
| `desktop-bridge-task.cmd` | Windows task | reads the host from `popit-shell/runlogs/toast/debian-host.txt`, calls `ensure` through `wsl.exe` |
| `family-desktop-bridge-watchdog` | Windows task, **every 1 minute** | registered successfully ("SUCCESS: The scheduled task … has successfully been created.") |
| `family-desktop-bridge` | Windows task, at logon | **not registered**: `ERROR: Access is denied.` — an onlogon task needs elevation; the watchdog covers the same case within a minute |
| `popit-desktop-link.service` + `popit-desktop-link-watch` | Debian systemd | `Restart=always`; `systemctl is-active popit-desktop-link` → `active`; writes `/run/popit-desktop-link` |
| `desktop_link` in `/health` | Debian | `{"…","desktop_link":"up"}` |

## Kill test 1 — supervisor gone, everything stopped, task triggered the way boot would

```
supervisors left: 1 / listeners on 2222: 2      (clean kill of strays)
SUCCESS: Attempted to run the scheduled task "family-desktop-bridge-watchdog".
supervisors: 1
2026-12-08T11:50:01Z supervisor starting (pid 2337) for 192.168.0.15
2026-12-08T11:50:01Z tunnel up attempt
```

Then, with **no command typed between the kill and the recovery**:

```
== heal test (kill tunnel + sshd, nothing typed after)
kill at 11:50:14Z
killed
listeners on 2222: 0
recovered in 4s at 11:50:20Z: DESKTOP-1PSLSA3
```

An earlier run of the same test recovered in **2 s** (`recovered in 2s at 11:49:44Z: DESKTOP-1PSLSA3`).
The supervisor's own log names the intermediate failure it rides out:
`Error: remote port forwarding failed for listen port 2222` / `tunnel exited with 255, retrying in 5s`,
then the next attempt holds.

## Real work on the drives, both digests

Through the harness (`desktop` tool), one command:

```
printf "bridge-roundtrip-2026-12-08\n" > /mnt/f/Documents/systems_orchestration_manager/projects/basement-chat/logs/desktop-roundtrip.txt
sha256sum …/desktop-roundtrip.txt ; sha256sum …/AGENTS.md ; head -2 …/AGENTS.md
```

Reported through the tunnel:

| File | digest through the tunnel |
|---|---|
| `…/logs/desktop-roundtrip.txt` | `13441932755d39a777f0868b73d10c60c475151979a2bd8ebe14798250569ebe` |
| `…/AGENTS.md` | `7c1d17643c9d4c69636e4128d3a0d77b0f7774eee062b8ea4777ea9b20025c55` |

Measured on the Windows side, same files:

```
13441932755d39a777f0868b73d10c60c475151979a2bd8ebe14798250569ebe *projects/basement-chat/logs/desktop-roundtrip.txt
7c1d17643c9d4c69636e4128d3a0d77b0f7774eee062b8ea4777ea9b20025c55 *AGENTS.md
```

Byte-identical, both directions, and the file was read back through the harness's own path, not by a
local `cat`. Content: `bridge-roundtrip-2026-12-08`.

## The harness after all of it

```
tool|desktop exit 0 :: hostname; ls /mnt/f/Documents | head -2 :: sha256:c0f42e4fa668a43632837513e94…
tool|sh exit 0 :: echo machine-ok; systemctl is-active popit-basement-chat; systemctl is-active popi…
```

Model output: `DESKTOP-1PSLSA3 / 005_png_a214556.png / 006_png_612b6fcf.png` and
`machine-ok / active / active`. `/health`: `"key":true,"chats":3,"desktop_link":"up"`,
`contract_bytes:228667`, binary rebuilt and `systemctl is-active popit-basement-chat` → `active`.

## What genuinely cannot be automated from here

1. **A Windows reboot was not performed.** Nothing in this session restarted the owner's machine. What
   was proven is the mechanism a reboot relies on: the watchdog task starts the supervisor, the
   supervisor starts sshd and the tunnel, and the link recovers with no human command. A real reboot is
   the owner's call, and the first minute after logon is the window it covers.
2. **The `ONLOGON` task needs an administrator.** `ERROR: Access is denied.` as the current user. One
   elevated `schtasks /Create …` (command in `deploy/README.md`) adds it; the minute watchdog already
   covers boot without it.
3. **WSL sshd is not a Windows service.** It is started by the supervisor inside the WSL distro, which
   is why the watchdog exists rather than a service dependency. If WSL itself is unregistered or the
   distro is renamed, the bridge is gone.
4. **Key rotation is manual**: `/root/.ssh/desktop_ed25519` on Debian and its public half in WSL's
   `authorized_keys`.
