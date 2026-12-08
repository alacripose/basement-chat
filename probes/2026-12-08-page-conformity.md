# Probe — the page stopped being devkit-generated (2026-12-08)

## What was run

```
orchestration-devkit/target/release/devkit-example.exe selftest
orchestration-devkit/target/release/devkit-example.exe page --audit projects/basement-chat/web/index.html
orchestration-devkit/target/release/devkit-example.exe page --pins projects/basement-chat/web/index.pins.json \
    --out projects/basement-chat/data/probes/render-check.html
diff render-check.html web/index.html
```

## What it said

- `selftest`: **156/158 held, 2 refused.**
  - `REFUSED a-pinned-page-in-the-repo-holds` — `page-not-generated: …/web/index.html is not what
    …/web/index.pins.json renders (blake3:675bbebd96ebe9de0ae65c37c5a2cc3cfdbb71796460ae06dee45b76ecbb08d1)`.
  - `REFUSED every-pinned-page-in-the-repo-holds` — `2 page(s) through the door, 1 refused`.
- `page --audit web/index.html`: **held**, `blake3:fb7e538b5b6734b5d4ccef2b31b42e608db74c9dc63770c2cc3839f7a594338c`.
  The contour admission rule passes; this is not a contour fault.
- Rendering the pins: `page-written`, 2645 bytes, `blake3:675bbebd…` — the digest the selftest expects.
- `diff`: exactly two additions, both mine — the `code-toggle` button in the header and the `#code`
  section before `#busy`. Nothing else differs.

`render-check.html` is kept at `projects/basement-chat/data/probes/render-check.html`.

## Classification

**Capability migration defect caused by this Civilian, not a DevKit defect and not a Freebuff defect.**
The family rule is that a page is rendered from pins; I added the R9 Code panel by editing the generated
HTML, so the page and its pins diverged and the kit's own audit named it. The kit behaved correctly: it
refused the page rather than accepting it.

## Corrective work, scoped by the diff

`orchestration-devkit/src/page.rs` renders from the pins and currently expresses one header action and the
blocks `chat-log`, `attachment`, `composer`, `paragraph`, `footer`. The page needs two pins features it does
not have:

1. a header `actions` list (so `Code` and `Clear` both render), and
2. a `code-panel` block (path input, Read/Save, editor, command input, Run, output line).

Then: rebuild the kit with `cargo build --release`, re-render `index.html` from the extended pins, re-run
`selftest` to **158/158**, and mirror the changed kit to the Debian host, because a kit file that differs
between the two machines is `family-devkits-do-not-drift`.

## Why it is recorded and not done in this pass

Deleting the Code panel to make the audit green would undo R9's verified surface — a descope to satisfy a
check. Doing half the renderer change (pins written, kit not rebuilt and not mirrored) would leave two
machine copies of the kit disagreeing, which is its own collision. The work is therefore written down with
its exact scope, and it is the first item of the next pass.

## Not claimed

The page still serves and every verified behaviour (R4, R9, R11) still works; what is false is the claim
that this page is generated from its pins. That claim is withdrawn until the renderer is extended and the
pins re-rendered.
