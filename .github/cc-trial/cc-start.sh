#!/bin/bash
# 段4: 空のデータで起動し、DB を作る許しを外してもう一度だけ起動し直す。使い方: bash cc-start.sh
set -euo pipefail
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
base=$HOME/concordia
unit=concordia-try.service
url=http://127.0.0.1:11211
fail() { echo "NG: $1"; exit 1; }
mem=$(awk '/^MemAvailable:/ {print int($2 / 1024)}' /proc/meminfo)
disk=$(df -Pm "$HOME" | awk 'NR == 2 {print $4}')
[ "$mem" -ge 400 ] || fail "空きメモリが ${mem} MB。400 MB 要る"
[ "$disk" -ge 2048 ] || fail "ディスクの空きが ${disk} MB。2048 MB 要る"
swap=$(vmstat 2 6 | tail -5 | awk '{sum += $7 + $8} END {print int(sum / NR)}')
[ "$swap" -le 500 ] || fail "swap の出入りが毎秒 ${swap} KB。メモリが足りていない"
if ss -Hltn 'sport = :11211' | grep -q .; then fail "11211 番がもう使われている"; fi
controllers=$(cat "/sys/fs/cgroup/user.slice/user-$(id -u).slice/user@$(id -u).service/cgroup.controllers")
for name in cpu memory pids; do [[ " $controllers " == *" $name "* ]] || fail "$name の上限が効かない"; done
[ ! -e "$base/try/keys" ] || fail "鍵がもうある。初めての起動ではない"
echo "起動の前: 空きメモリ ${mem} MB、ディスク ${disk} MB、swap 毎秒 ${swap} KB"

epoch() {	# 答えるまで最長15秒待ち、台帳の世代を返す
	for _ in $(seq 75); do
		systemctl --user is-active --quiet "$unit" || return 1
		if body=$(curl -fsS -m 2 "$url/v1/session-runs/ledger" 2>/dev/null); then
			[[ $body == *'"halted":false'* ]] || return 1
			sed -E 's/.*"ledgerEpoch":"([^"]+)".*/\1/' <<< "$body"
			return 0
		fi
		sleep 0.2
	done
	return 1
}
give_up() {
	systemctl --user stop concordia-try-guard.timer "$unit" || true
	journalctl --user -u "$unit" -n 20 --no-pager -o cat || true
	fail "$1。Cc は止めた"
}
systemctl --user daemon-reload
systemctl --user start concordia-try-guard.timer
systemctl --user start "$unit"
first=$(epoch) || give_up "最初の起動で答えない"
sed -i '/^CONCORDIA_DB_CREATE=/d' "$base/try/concordia.env"
systemctl --user restart "$unit"
second=$(epoch) || give_up "起動し直した後に答えない"
[ "$first" = "$second" ] || give_up "台帳の世代が変わった"
echo "OK: 起動した。起動し直しても台帳の世代が同じ"
