# T-BASEMENT-0002 — the chat is not usable by a person: a click on Send does nothing

**Opened:** 2026-12-08. **Owner verbatim:** *"So far the basement chat app does not function as a user."*

basement-chat has no GitHub remote, so this ticket lives here and the ruling
`2026-12-01-owner-work-becomes-a-github-ticket.jsonl` is satisfied by this file plus a commit on a named branch.

## What a person saw

The install page showed `identity unreadable` and never rendered a digest, and pressing Send in the chat
produced no message.

## Measured, in this checkout and in the local browser

| Fact | Measurement | How |
|---|---|---|
| `/identity.json` was not JSON | `JSON.parse` → `SyntaxError: Bad escaped character in JSON at position 379 (line 1 column 380)` | page evaluation |
| Cause | `"certificate_file":"F:\Documents\…"` — the Windows path was concatenated into the body unescaped | `curl` body |
| The fetch "succeeded" | HTTP 200 for the same document | page fetch + curl |
| Install page state | `identity unreadable`, digests left at their HTML placeholders | DOM read |
| Service worker | `basement-chat-v2` held `/install` and `/install.js`; the cached script survived the fix on disk | `caches.keys()` + `cache.keys()` |
| Send button hit target | `document.elementFromPoint(840, 704)` → `send`; no overlay, `pointer-events: auto` | DOM read |
| A click on Send | **zero** `pointerdown`/`mousedown`/`mouseup`/`click` events reached the document | capture listeners on `document` |
| The same click on example.com | **zero** events and no navigation | a page that is not this app |
| The browser surface | `document.visibilityState === "hidden"`, `document.hasFocus() === false`, screenshot was a still frame ("the browser has paused its animations and timers") | page + screenshot |
| The same click once the surface produced frames | `pointerdown:send`, `mousedown:send`, `mouseup:send`, `click:send`; input cleared; user bubble + model reply `clicked` | recording session + capture listeners |

## Root cause

The click was not swallowed by the app. The browser surface was frozen and not composited, so the browser
never dispatched pointer or key events to any page — the same click produced nothing on example.com. When
the surface was made to produce frames, the identical click arrived on `#send` and the message posted.
The app-side fault that made the page look dead to a person was the invalid `/identity.json`; the service
worker then kept serving the pre-fix install script out of its cache.

## Acceptance

- A real pointer click on Send posts the message and renders the model reply.
- Enter in the composer does the same.
- Reload renders the conversation from `/api/history`.
- `/install` renders the certificate digests with an empty console.
- The service worker cache holds only shell files; `/install`, `/install.js` and `/identity.json` are never cached.
- `/identity.json` parses under a strict JSON reader.
- The server answers on the LAN address and on 127.0.0.1, matching the certificate's own SAN.

## Evidence to carry in the commit

Digests of `server/basement_chat.cpp`, `web/sw.js`, `web/install.js`, `/identity.json` and the record row.
