#!/bin/bash
set -eu
cd "$(dirname "$0")"
: "${DEPS:?directory with lapilli, lorica, deps/include/nlohmann, deps/usr/include/sqlite3.h}"
candidate=c3c803a6fbceb6fd2dfdf0662e03ba587c3f9120
test "$(git -C "$DEPS/lapilli" rev-parse HEAD)" = f4aa7d5595478b1ff5208d9cd588f51432df95fb
test "$(git -C "$DEPS/lorica" rev-parse HEAD)" = cab4f12086e30484f249d1b4aa479bf7cdec13a9
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
here=$PWD
git -C ../.. archive "$candidate" native/src/{ana,shared} native/tests/ana | tar -x -C "$tmp"
cd "$tmp"
cat > compile <<'SCRIPT'
#!/bin/bash
set -eu
g++ -std=c++23 -Wall -Wextra -I"$PWD/native/src" -I"$PWD/native/tests" -I"$DEPS/lorica/include" \
    -I"$DEPS/deps/include" -I"$DEPS/deps/usr/include" -I"$DEPS/lapilli/native/include" \
    -I"$DEPS/lapilli/cpp/sqlite/include" -DCONCORDIA_ANA_FIXTURE_DIR="\"$PWD/native/tests/ana/fixtures\"" \
    -c "$1" -o "$(echo "$1" | tr / _).o"
SCRIPT
printf '%s\n' native/src/ana/{contract,engine,ledger,services}/*.cpp native/src/shared/{iso_time,text}.cpp \
    "$DEPS/lapilli/native/src/core/json.cpp" "$DEPS/lapilli/native/src/crypto/crypto.cpp" \
    "$DEPS"/lapilli/cpp/sqlite/src/*.cpp | xargs -P 4 -n1 bash compile
bash compile "$here/workflow_probe.cpp"
g++ ./*.o -l:libsqlite3.so.0 -lcrypto -o workflow
cd "$here"
"$tmp/workflow"
