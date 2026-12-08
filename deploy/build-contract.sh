#!/bin/sh
# Assembles the civilian contract the basement-chat assistant is given, from the family registers
# themselves. Nothing is summarized: each source is carried whole, with its size and sha256, so the
# model receives the same text an auditor reads and the file can be checked against the sources.
# Debian-side registers are carried as fetched copies under contract/sources/ (see fetch-contract-sources.sh);
# a source that is not present is recorded as absent rather than silently dropped.
# Usage: build-contract.sh [out]
set -eu
OUT=${1:-contract/civilian-contract.md}
mkdir -p "$(dirname "$OUT")"
: > "$OUT"

carry() {
  src=$1
  if [ ! -f "$src" ]; then
    printf '<!-- source absent: %s -->\n\n' "$src" >> "$OUT"
    return
  fi
  bytes=$(wc -c < "$src" | tr -d ' ')
  digest=$(sha256sum "$src" | cut -d' ' -f1)
  {
    printf '<!-- source: %s | bytes %s | sha256 %s -->\n' "$src" "$bytes" "$digest"
    printf '## %s\n\n' "$src"
    cat "$src"
    printf '\n\n'
  } >> "$OUT"
}

carry /f/Documents/systems_orchestration_manager/AGENTS.md
carry /f/Documents/popit-shell/docs/family-development-policy.md
carry /f/Documents/civilian-restore/docs/FAMILY-PROJECT-AUDIT.md
carry /f/Documents/civilian-restore/docs/FAMILY-FIXTURE-COVERAGE.md
carry /f/Documents/popit-shell/docs/civilians-from-openlock-brief.md
carry contract/sources/debian-cua-devkit-AGENTS.md
carry contract/sources/debian-popit-driver-AGENTS.md
carry contract/sources/cua-civilian-acceptance.md

printf '<!-- contract: bytes %s | sha256 %s -->\n' "$(wc -c < "$OUT" | tr -d ' ')" \
  "$(sha256sum "$OUT" | cut -d' ' -f1)" >> "$OUT"
sha256sum "$OUT"
wc -c "$OUT"
