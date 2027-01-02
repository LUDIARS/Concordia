#!/bin/bash
# 確認表 (a) のうち、機械の中で見る物。何も変えず、秘密の値も出さない。使い方: bash cc-check.sh <コミット40桁>
set -uo pipefail
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
REV=${1:?コミットの40桁が要る}
LIMIT_MB=${LIMIT_MB:-110}
base=$HOME/concordia
unit=concordia-try.service
url=http://127.0.0.1:11211
bad=0
check() { if [ "$2" = yes ]; then echo "合格   $1"; else echo "不合格 $1"; bad=1; fi; }
yes_if() { if "$@" > /dev/null 2>&1; then echo yes; else echo no; fi; }

health=$(curl -fsS -m 5 "$url/v1/health" || true)
ok=yes
for part in '"ok":true' '"runtime":"native"' '"mode":"org"' "\"version\":\"$REV\""; do [[ $health == *"$part"* ]] || ok=no; done
check "1 版と動き方" $ok
listen=$(ss -Hltn 'sport = :11211' | awk '{print $4}' | sort -u)
check "2 127.0.0.1 だけで待つ (${listen//$'\n'/ })" "$(yes_if test "$listen" = 127.0.0.1:11211)"
page=$(curl -fsS -m 5 "$url/" || true)
check "3 画面を返す" "$([[ $page == *'<div id="root">'* ]] && echo yes || echo no)"
ledger=$(curl -fsS -m 5 "$url/v1/session-runs/ledger" || true)
check "4 台帳が止まっていない" "$([[ $ledger == *'"halted":false'* ]] && echo yes || echo no)"
check "5 DB を作る許しを外してある" "$(grep -q '^CONCORDIA_DB_CREATE=' "$base/try/concordia.env" && echo no || echo yes)"
check "7 鍵は持ち主だけが読める" "$([ "$(stat -c %a "$base/try/keys")" = 700 ] && [ "$(stat -c %a "$base/try/keys/parent.keys")" = 600 ] && echo yes || echo no)"
cg=/sys/fs/cgroup$(systemctl --user show "$unit" -p ControlGroup --value)
limits=$(cat "$cg/memory.high" "$cg/memory.max" "$cg/memory.swap.max" "$cg/cpu.max" | tr '\n' ' ')
check "8 上限 (${limits% })" "$(yes_if test "$limits" = '134217728 201326592 0 50000 100000 ')"
for _ in $(seq 60); do curl -fsS -m 5 -o /dev/null "$url/v1/control/cards" || bad=1; done
peak=$(($(cat "$cg/memory.peak") / 1048576))
now=$(($(cat "$cg/memory.current") / 1048576))
check "9 メモリの最大 ${peak} MB (いま ${now} MB、基準 ${LIMIT_MB} MB 以下)" "$(yes_if test "$peak" -le "$LIMIT_MB")"
log=$(journalctl --user -u "$unit" --no-pager -o cat 2>/dev/null)
if [[ $log == *'listening on 127.0.0.1:11211'* ]]; then
	hits=$(grep -cFf <(sed -n '3,5p' "$base/try/keys/parent.keys") <<< "$log")
	check "12 ログに鍵の値が無い" "$(yes_if test "${hits:-1}" = 0)"
else
	echo "保留   12 ログが読めない (journalctl --user)"
fi
pid=$(systemctl --user show "$unit" -p MainPID --value)
out=$(ss -Htnp state established 2>/dev/null | grep "pid=$pid," | awk '{print $4}' | grep -vE '^(127\.|\[::1\])' || true)
check "外へのつなぎが無い" "$(yes_if test -z "$out")"
systemctl --user show "$unit" -p ActiveState,NRestarts,Result,TasksCurrent
awk '/^MemAvailable:/ {print "空きメモリ " int($2 / 1024) " MB"}' /proc/meminfo
df -h "$HOME" | tail -1
exit $bad
