# basement-chat

The owner's real-world agent chat: a TLS-only server on the office machine and a phone-first page that
talks to DeepSeek about organizing the basement. It was first attempted in a temp directory on C: on
2026-12-08 and was lost when that was refused; this is the same surface, kept under the office on F:.

## Run

```sh
build.cmd
basement-chat.exe --host 192.168.0.2 --port 8443
```

The banner prints the origin, the certificate path and its SHA-256. `--host` defaults to `127.0.0.1`, so
nothing is exposed unless the operator names the interface. There is no plain-HTTP listener in the
binary at all: a plain request on the TLS port gets no HTTP answer (`plain-http-refused`).

## Put it on the phone

1. Copy `data/basement-chat-cert.pem` to the phone.
2. Install it as a CA: on Android, Settings → Security → Encryption & credentials → Install a
   certificate → CA certificate; on iOS, mail or AirDrop the file, install the profile, then enable
   full trust in Settings → General → About → Certificate Trust Settings.
3. Open `https://192.168.0.2:8443`. The certificate carries `subjectAltName = IP:192.168.0.2`, so the
   name matches and the page loads without a warning once the certificate is trusted.

The certificate is generated on first run for the address given to `--host`, and regenerated when that
address changes. A stale certificate is worse than none: the phone would trust it and still refuse the
name.

## The DeepSeek key

The key stays on this machine. Write it, and nothing else, into:

```
secret/deepseek.key
```

The server reads it per request, so a running server picks it up without a restart. It is never written
to the page, the log or the conversation file. Until the file exists the page shows one setup card and
the API answers `deepseek-key-absent` (503) — measured, not assumed.

## What the page can and cannot prove

- It refuses to run on anything but `https:` (`origin-not-https`).
- It is served with a CSP that allows no third-party script, style or connection.
- `/identity.json` publishes the certificate fingerprint the page shows in the footer; the server
  prints the same value at startup, so a person can compare them.
- The page cannot prove its own certificate to itself. A page delivered by the server cannot be the
  witness against that server. The installed certificate and the compared fingerprint are the evidence;
  no `verified: true` is claimed here.

## Routes

| route | answer |
|---|---|
| `GET /` | the app shell |
| `GET /health` | `{"held":true,…,"key":<bool>}` |
| `GET /identity.json` | fingerprint, origin, no-store |
| `GET /api/history` | the stored conversation, last 100 rows |
| `POST /api/chat` | `{"text":"…"}` → `{"reply":"…","at":"…"}` |
| `POST /api/clear` | `{"confirm":"clear"}` |

The conversation is `data/chat.jsonl`, one JSON object per line, written by the server. The browser
sends only the new message; the history the model sees is the server's own file, so a client cannot
rewrite the transcript by posting a doctored message array.

## Selftest

```sh
basement-chat.exe selftest
```

Starts a real TLS listener on loopback and drives it with a real Schannel client. Ten rows, all
required to hold: certificate-sha256, certificate-pem, certificate-san, tls-index, route-absent,
traversal-absent, deepseek-key-absent, identity-fingerprint, text-absent, plain-http-refused.

## Limits

- Shokado is not on this host (`bto-c`, `skd-val`), so no shader path is claimed.
- No streaming, no accounts, one conversation.
- The Windows Firewall asks once, on the first inbound connection from the phone.
- The reverse direction is outbound HTTPS to `api.deepseek.com` through WinHTTP, so the machine must
  have internet access; the phone needs only the LAN.
