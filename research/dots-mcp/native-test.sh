#!/bin/bash
set -eu
cd "$(dirname "$0")"
: "${DEPS:?directory with lapilli, lorica, deps/include/nlohmann, deps/usr/include/sqlite3.h}"
candidate=c3c803a6fbceb6fd2dfdf0662e03ba587c3f9120
test "$(git -C "$DEPS/lapilli" rev-parse HEAD)" = f4aa7d5595478b1ff5208d9cd588f51432df95fb
test "$(git -C "$DEPS/lorica" rev-parse HEAD)" = cab4f12086e30484f249d1b4aa479bf7cdec13a9
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git -C ../.. archive "$candidate" native/src/ana/{contract,ledger} | tar -x -C "$tmp"
g++ -std=c++23 -Wall -Wextra -Wpedantic -I"$tmp/native/src" -I"$DEPS/lorica/include" \
    -I"$DEPS/deps/include" -I"$DEPS/deps/usr/include" -I"$DEPS/lapilli/native/include" \
    -I"$DEPS/lapilli/cpp/sqlite/include" ledger_probe.cpp "$tmp/native/src/ana/ledger/sqlite_store.cpp" \
    "$DEPS/lapilli/native/src/core/json.cpp" "$DEPS"/lapilli/cpp/sqlite/src/*.cpp \
    -l:libsqlite3.so.0 -o "$tmp/probe"
"$tmp/probe" "$tmp/state.db"
