#!/bin/bash
# 戻す: 試しの Cc と見張りだけを止める。--remove を付けると、起動の設定も消す。データと鍵のフォルダは残す
set -euo pipefail
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
began=$(date +%s%N)
systemctl --user stop concordia-try-guard.timer concordia-try.service
echo "止めた ($((($(date +%s%N) - began) / 1000000)) ミリ秒)"
systemctl --user show concordia-try.service -p ActiveState,Result
if [ "${1:-}" = --remove ]; then
	cd "$HOME/.config/systemd/user"
	rm -f concordia-try.service concordia-try-guard.service concordia-try-guard.timer
	systemctl --user daemon-reload
	echo "起動の設定を消した"
fi
