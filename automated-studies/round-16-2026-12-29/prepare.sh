#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
sha256sum -c --quiet SHA256SUMS
mkdir base15
unzip -q history/MOSAIC-Search-Round-15-2026-12-29.zip -d base15
(cd base15 && bash prepare.sh)
