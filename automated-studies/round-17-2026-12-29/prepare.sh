#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
sha256sum -c --quiet SHA256SUMS
mkdir base16
unzip -q history/MOSAIC-Search-Round-16-2026-12-29.zip -d base16
(cd base16 && bash prepare.sh)
