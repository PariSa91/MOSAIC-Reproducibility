#!/usr/bin/env bash
set -euo pipefail
D=$(cd "$(dirname "$0")" && pwd)
cd "$D"
python report.py >validation.log
python hit_rates.py
python coverage.py
