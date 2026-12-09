# The desktop bridge: how the Debian harness reaches the owner's Windows machine

The harness runs on the physical Debian host. The owner's drives are on the Windows machine. Debian
cannot open a connection to Windows (no ICMP answer from 192.168.0.2; ports 22, 445 and 5985 refused),
so the link is built the other way round — from the desktop, using the transport the family already
has: the desktop's WSL, which is the transport to the Debian machine and never a workspace.

```
harness (Debian)  --ssh-->  127.0.0.1:2222  --reverse tunnel-->  WSL sshd:2222  -->  /mnt/c /mnt/d /mnt/f
                                                                                    cmd.exe / powershell.exe
```

## The pieces

| File | Runs where | What it does |
|---|---|---|
| `desktop-bridge-supervisor.sh` | WSL, root, kept at `/root/` | one instance (flock), starts `sshd` if 2222 is not bound, holds the reverse `ssh -N -R 2222:127.0.0.1:2222` with `ServerAliveInterval=15 ServerAliveCountMax=3`, re-runs it every time it exits |
| `desktop-bridge-ensure.sh` | WSL, root, kept at `/root/` | idempotent starter used by the Windows task; pidfile in `/run`, so it can tell "already running" from "not running" |
| `desktop-bridge-clean.sh` | WSL, root | kills every stray supervisor, tunnel and sshd, and reports what is left |
| `desktop-bridge-task.cmd` | Windows | the scheduled task's entry point; reads the Debian host from the family's existing host file, then calls `ensure` through `wsl.exe` |
| `bridge-heal-test.sh` | desktop office checkout | kills the tunnel and the WSL sshd, then polls the Debian forward until the harness's own path answers, printing the seconds it took |
| `popit-desktop-link-watch` + `popit-desktop-link.service` | Debian | `Restart=always` watcher: every 10 s it measures whether loopback 2222 is bound and logs the state change; `/health` reports it as `desktop_link` |

## Windows persistence

Two scheduled tasks are registered for the current user:

```
schtasks /Create /TN "family-desktop-bridge-watchdog" /TR "F:\Documents\systems_orchestration_manager\projects\basement-chat\deploy\desktop-bridge-task.cmd" /SC MINUTE /MO 1 /F
schtasks /Create /TN "family-desktop-bridge"          /TR "...same..." /SC ONLOGON /F
```

The minute watchdog is what actually recovers the link: it survives a Windows restart, a dropped
tunnel, and WSL itself being shut down, because it only has to notice that the supervisor is gone and
start it again. **Registering the `ONLOGON` task needs an administrator** (`ERROR: Access is denied.`
as the normal user, measured) — the watchdog alone covers boot within a minute, so the logon task is a
convenience that needs one elevated command:

```
schtasks /Create /TN "family-desktop-bridge" /TR "F:\Documents\systems_orchestration_manager\projects\basement-chat\deploy\desktop-bridge-task.cmd" /SC ONLOGON /F
```

## Manual fallback

If the link is down and the task has not caught it yet:

```
wsl.exe -d Debian -u root -- /bin/sh /root/desktop-bridge-ensure.sh <debian-host>
```

`sh desktop-bridge.sh <debian-host>` (from WSL) is the older single-shot version of the same thing and
is kept because it prints the failure if one happens.

## First-time setup that is not automatic

- `openssh-server` installed in the desktop's WSL (done 2026-12-08, port 2222).
- The Debian host's `/root/.ssh/desktop_ed25519` public half in WSL's `/root/.ssh/authorized_keys`
  (done 2026-12-08). A key rotation has to be repeated by hand on both sides.
- The `ONLOGON` task above, if the owner wants logon-time symmetry rather than "within a minute".

## Accounts and reset

The first visit to `/sign-up` creates the owner account. A password is stored only as a scrypt hash, never as
plain text. `/sign-in` takes the username and password, `/api/signout` revokes the current session, and the
Account button in the chat changes the password.

A lost password is recovered without email. Run this as root on the Debian host:

```
/srv/basement-chat/deploy/reset-token.sh <username>
```

It prints a token once. The token works once, expires in 15 minutes, and is stored only as a hash. Enter it with
the new password at `/reset`.
