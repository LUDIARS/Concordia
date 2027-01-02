#!/bin/bash
# 前の版に戻す。cc の道が残っていたら戻さずに止まる。使い方: bash cc-back.sh
set -euo pipefail
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
base=$HOME/concordia
unit=concordia-try.service
file=$HOME/.config/systemd/user/$unit
fail() { echo "NG: $1"; exit 1; }
[ -s "$base/back/concordia.env" ] && [ -s "$base/back/$unit" ] || fail "控えが無い"
if [ "${ROUTE_CHECKED:-}" != 1 ]; then
	routes=$(curl -fsS -m 5 http://127.0.0.1:20241/config) || fail "トンネルの道が読めない"
	[[ $routes != *'"cc.ai-run-do.com"'* ]] || fail "cc の道がまだある。先に道を消す"
fi
live=$(python3 - "$base/try/data/concordia.db" <<'PY'
import sqlite3, sys
db = sqlite3.connect(f"file:{sys.argv[1]}?mode=ro", uri=True)
names = [row[1] for row in db.execute("PRAGMA table_info(federation_sites)")]
print(db.execute("SELECT count(*) FROM federation_sites WHERE scope IS NOT NULL AND status = 'active'").fetchone()[0] if "scope" in names else 0)
PY
)
[ "$live" = 0 ] || fail "申請から入った拠点が $live 件生きている。先に /joins で全部取り消す"
systemctl --user stop concordia-try-guard.timer "$unit"
cp -p "$base/back/concordia.env" "$base/try/concordia.env"
cp -p "$base/back/$unit" "$file"
systemctl --user daemon-reload
systemctl --user start concordia-try-guard.timer "$unit"
old=$(sed -n 's/^EXCUBITOR_SERVICE_VERSION=//p' "$base/try/concordia.env")
for _ in $(seq 75); do
	if [[ $(curl -fsS -m 2 http://127.0.0.1:11211/v1/health 2>/dev/null) == *"\"version\":\"$old\""* ]]; then echo "OK: 前の版 ${old:0:8} に戻した"; exit 0; fi
	sleep 0.2
done
systemctl --user stop concordia-try-guard.timer "$unit"
fail "前の版が答えない。Cc は止めた"
