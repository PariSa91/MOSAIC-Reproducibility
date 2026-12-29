#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
sha256sum -c --quiet SHA256SUMS
mkdir base14
unzip -q history/MOSAIC-Search-Round-14-2026-12-29.zip -d base14
(cd base14 && bash prepare.sh)
