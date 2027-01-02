#!/bin/bash
# 口を見る。何も変えない。使い方: bash cc-doors.sh closed (本人がつなぐ前) | open (つないだ後)
set -uo pipefail
want=${1:?closed か open}
cc=http://127.0.0.1:11211
name=cc.ai-run-do.com
bad=0
command -v ss > /dev/null || { echo "NG: ss が無い。口を見られない"; exit 1; }
check() { if [ "$2" = "$3" ]; then echo "合格   $1 ($2)"; else echo "不合格 $1: $2 (合格は $3)"; bad=1; fi; }
ask() { curl -s -m 10 -o /dev/null -w '%{http_code}' "$@" || true; }
where() { curl -s -m 10 -o /dev/null -w '%{http_code} %{redirect_url}' "$@" | cut -d'?' -f1; }
at() { ss -Hltn "sport = :$1" | awk '{print $4}' | sort -u | tr '\n' ' ' | sed 's/ $//'; }

check "画面の口は機械の中だけ" "$(at 11211)" 127.0.0.1:11211
for port in 11240 11241 11242; do
	if [ "$want" = open ]; then check "$port 番が開いた" "$(at $port)" "127.0.0.1:$port"; else check "$port 番は閉じている" "$(at $port)" ""; fi
done
check "公開の名前で読む" "$(ask -H "Host: $name" $cc/v1/control/cards)" 401
check "公開の名前で書く" "$(ask -X POST -H "Host: $name" $cc/v1/control/cards)" 401
check "トンネルの印だけで、名前を偽る" "$(ask -H 'cf-connecting-ip: 192.0.2.1' $cc/v1/control/cards)" 401
check "人が開けばログインへ" "$(where -H "Host: $name" -H 'sec-fetch-mode: navigate' $cc/)" "303 $cc/auth/cernere/login"
check "ログインは Cernere の画面へ" "$(where -H "Host: $name" -H 'sec-fetch-mode: navigate' $cc/auth/cernere/login)" "303 https://cr.ai-run-do.com/connect"
check "イベントログが点いた (機械の中から)" "$(ask $cc/v1/event-feed)" 200
exit $bad
