#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
test -d round14
test -d history
sha256sum -c --quiet SHA256SUMS
test ! -e base13
mkdir base13
unzip -q history/MOSAIC-Search-Round-13-2026-12-28.zip -d base13
(cd base13 && bash prepare.sh)
echo "Round 14 and its archived predecessor verified."
