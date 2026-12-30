#!/usr/bin/env bash
set -euo pipefail
umask 077
: "${OUT:?new absolute output directory}"
: "${DEPS:?absolute directory of pinned Portus and Lorica files}"
[[ "$OUT" == /* && "$DEPS" == /* && ! -e "$OUT" ]]
mkdir "$OUT"
cd "$(dirname "$0")"
export PYTHONPATH="$DEPS/python"
python3 -Bu ../test_http.py "$OUT/local"
python3 -Bu verify.py "$OUT/link"
OUT="$OUT/action" bash check_action.sh
