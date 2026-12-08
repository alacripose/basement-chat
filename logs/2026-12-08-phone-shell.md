# 2026-12-08 — the top half of the phone was dead; the shell is one viewport now

Owner, verbatim: *"and I can’t even fucking interact with the top half of the pwa on my phone which popit
shell already fucking fixed"*. He is right that the family had already solved this, and the fix is taken
from `F:/Documents/popit-shell/ui/phone.css`, not invented here.

## What was measured first, at 390 × 844

| fact | value |
|---|---|
| document height | 15,282 px; the *body* was the scroll container |
| `.log` | 15,060 px tall, `overflow: visible` |
| `.bar` | `position: sticky`, `backdrop-filter: blur(8px)`, 123 px tall at this width |
| `.composer` | `position: sticky; bottom: 0` |
| hit at y = 130 / 200 / 400 | the log's contents, under a bar that floats over them while scrolling |
| header buttons at y = 47 | `code-toggle`, `clear` — reachable, but only after the page scrolled to them |

A body that scrolls under a sticky header and a sticky composer moves the bar across the reading area: on a
phone the top band is the bar, and the conversation beneath it cannot be reached without scrolling it out
from under the overlay. popit-shell avoids the whole class by making the shell one viewport tall with the
conversation scrolling inside its own box.

## What changed (`web/styles.css`, `web/app.js`)

- `body` is `height: 100dvh; overflow: hidden` — one viewport, no document scroll.
- `.bar` and `.composer` are docked flex items (`position: relative`), not sticky overlays.
- `.log` is the scroll box: `flex: 1; min-height: 0; overflow-y: auto; -webkit-overflow-scrolling: touch;
  overscroll-behavior: contain`.
- safe-area insets carried as `--safe-top/--safe-bottom/…` with `0px` fallbacks, the way popit-shell does it.
- `touch-action: manipulation` and no tap highlight on buttons, inputs and the attach label.
- `.code` is `flex: none`, capped at `45dvh` with its own scroll, so the panel cannot swallow the conversation.
- `app.js` `scroll()` scrolls **the log**, not the window, instantly, with a `requestAnimationFrame` second
  pass: a smooth scroll restarted by every 400 ms stream sample never finishes, which is why the newest line
  sat just below the fold.

## Measured after, same viewport

| check | value |
|---|---|
| document scrollable | **no** (`scrollHeight` 844 = viewport) |
| `.log` scrolls itself | yes — 15,060 scrollable against 639 client |
| header | docked at 0, 106 px tall, never over the log |
| composer | docked 745–815 |
| hits at y = 130 / 200 / 400 / 700 | all inside `#log` |
| `scroll()` result | `atBottom: true`, gap 0 |
| Code panel opened by a real click at phone size | visible, 274 px at top 471; log still scrollable (353 px client); hits at 120/200/300 stay in the log |

Deployed: `styles.css sha256 0908204b…`, `app.js` final `sha256 ebce4282…`, service `active`, page reloaded
from the host.

## Not verified

Nothing was exercised on a real iPhone or Android handset — this was Chromium at a 390 × 844 viewport, which
is why the layout was changed to the family's proven structure rather than tuned by eye. The specific
iOS/Android behaviours (URL-bar collapse, `100dvh` resize, notch insets) are the reason for adopting that
structure, not something this machine can prove.

## The waiting spinner, and why it was broken

Owner, verbatim: *"you also broke the fucking spinning loader which is supposed to be the one exception to the
contour if it can’t be done right."* He is right, and the cause is the contour audit itself.

Measured: the mark computed `border: 0px` with `background: none; clip-path: none` written **inline**, while
`animation: busy-turn … running` and `border-radius: 50%` came from the stylesheet untouched. Inline styles are
the only thing that beats the sheet, and `contour.js` writes exactly those three inline, in `refuse()`:
`auditSurfaces()` walks `querySelectorAll("*")` and treats any element with a non-zero border as an
un-contoured painted surface, so the ring was refused as `surface-not-nine-slice` and stripped to a still
block. That is why it read as a solid gold square in the screenshot.

Fixed as a **named exception in the runtime**, not an `!important`:

- `page.rs` emits the waiting mark with `data-contour-exempt="true"` and without `data-contour`.
- `contour.js` `auditSurfaces()` skips `element.closest("[data-contour-exempt]")` before the paint test, so
the exemption is claimed explicitly in markup and cannot be acquired by an ordinary rectangle by accident.
- `styles.css` draws a real ring — 12 px, 2 px stroke at 22 % gold with a solid gold top arc, `border-radius:
  50%` — a round shape whose rotation is visible, instead of a square outline that looks identical at 90°.

After: `border: 2px rgb(240, 196, 84)`, `border-radius: 50%`, `busy-turn:running`, `inlineStyle: null`,
`data-contour-exempt="true"`, `body[data-contour-audit] = held`, no refusal recorded. Kit rebuilt, page
re-rendered (`blake3:6d14a866…`, 3776 B), `selftest 159/159 held`, deployed with the served digests matching
(`index.html cd631d92…`, `contour.js 5ebbc0d2…`, `styles.css 7da6f35c…`).
