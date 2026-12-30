#!/usr/bin/env bash
set -euo pipefail
umask 077
cd "$(dirname "$0")"
: "${OUT:?new absolute output path}"
: "${DEPS:?absolute path to the pinned Portus and Lorica headers, sources and cbor2}"
[[ "$OUT" == /* && "$DEPS" == /* && ! -e "$OUT" ]]
sums="$PWD/action-deps.sha256"
(cd "$DEPS" && sha256sum -c "$sums")
build=$(mktemp -d)
trap 'rm -f "$build/frame.so"; rmdir "$build"' EXIT
g++ -std=c++23 -I"$DEPS" -fPIC -shared action_frame.cpp "$DEPS/portus/service_frame.cpp" -o "$build/frame.so"
FRAME_LIB="$build/frame.so" PYTHONPATH="$DEPS/python" python3 -Bu test_contract.py
FRAME_LIB="$build/frame.so" PYTHONPATH="$DEPS/python" python3 -Bu test_action.py "$OUT"
