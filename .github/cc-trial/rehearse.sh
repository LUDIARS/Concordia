#!/bin/bash
# 入れ替えの通し稽古 (GitHub の runner だけで使う)。Cernere とトンネルの答えだけが偽物
set -euo pipefail
export XDG_RUNTIME_DIR="/run/user/$(id -u)"
kit=$HOME/concordia/kit
base=$HOME/concordia
cc=http://127.0.0.1:11211
routes=$HOME/routes.json
unit=concordia-try.service
WANT=$(sha256sum "$base/incoming/$REV/concordia.tar.gz" | cut -d' ' -f1)
epoch() { curl -fsS "$cc/v1/session-runs/ledger" | sed -E 's/.*"ledgerEpoch":"([^"]+)".*/\1/'; }
keys() { sha256sum "$base/try/keys/parent.keys"; }
cold() { sync; echo 3 | sudo tee /proc/sys/vm/drop_caches > /dev/null; }
refused() { # 断られ、今の版が動いたまま、設定も同じ
	local before; before=$(cat "$base/try/concordia.env" | sha256sum)
	if "$@"; then echo "NG: 断るはずが通った"; exit 1; fi
	[ "$before" = "$(cat "$base/try/concordia.env" | sha256sum)" ]
	curl -fsS "$cc/v1/health" | grep -qF "\"version\":\"$OLD\""
	[ ! -e "$base/back" ] && [ ! -e "$base/releases/$REV" ]
}
code() { curl -s -m 10 -o /dev/null -w '%{http_code}' "$@" || true; }
same() { [ "$2" = "$3" ] && echo "合格   $1 ($2)" || { echo "不合格 $1: $2 (合格は $3)"; exit 1; }; }

case $1 in
swap)
	echo '{"config":{"ingress":[{"hostname":"cc-nexus.ai-run-do.com","service":"http://127.0.0.1:11240"},{"service":"http_status:404"}]}}' > "$routes"
	nohup node "$kit/fake-neighbours.mjs" "$routes" > /dev/null 2>&1 &
	sleep 1
	bash "$kit/cc-place.sh" "$OLD" "$(sha256sum "$base/incoming/$OLD/concordia.tar.gz" | cut -d' ' -f1)"
	bash "$kit/cc-start.sh"
	LIMIT_MB=192 bash "$kit/cc-check.sh" "$OLD"
	bash "$kit/measure.sh" old
	was=$(epoch); key=$(keys)

	echo "== 断る時"
	refused bash "$kit/cc-swap.sh" "$REV" "${WANT/?/$([ "${WANT:0:1}" = 0 ] && echo 1 || echo 0)}"
	cp "$routes" "$routes.ok"; sed -i 's/"cc-nexus.ai-run-do.com"/"cc.ai-run-do.com"/' "$routes"
	refused bash "$kit/cc-swap.sh" "$REV" "$WANT"
	cp "$routes.ok" "$routes"

	echo "== 1回目の入れ替え"
	cold
	bash "$kit/cc-swap.sh" "$REV" "$WANT"
	same "台帳の世代" "$(epoch)" "$was"; same "鍵" "$(keys)" "$key"
	journalctl --user -u "$unit" --no-pager -o cat | grep -F 'not linked yet'
	bash "$kit/measure.sh" new
	LIMIT_MB=192 bash "$kit/cc-check.sh" "$REV"
	node "$kit/load.mjs" 16000 & load=$!
	while kill -0 "$load" 2>/dev/null; do sleep 3; bash "$kit/measure.sh" new-under-load; done
	wait "$load"
	bash "$kit/measure.sh" new-load-end

	echo "== 戻し"
	sed -i 's/"cc-nexus.ai-run-do.com"/"cc.ai-run-do.com"/' "$routes"
	if bash "$kit/cc-back.sh"; then echo "NG: cc の道があるのに戻した"; exit 1; fi
	curl -fsS "$cc/v1/health" | grep -qF "\"version\":\"$REV\""
	cp "$routes.ok" "$routes"
	began=$(date +%s%N); bash "$kit/cc-back.sh"; echo "戻すのに $((($(date +%s%N) - began) / 1000000)) ミリ秒"
	same "台帳の世代" "$(epoch)" "$was"; same "鍵" "$(keys)" "$key"
	LIMIT_MB=192 bash "$kit/cc-check.sh" "$OLD"

	echo "== 2回目の入れ替え (1回目の跡は脇へ)"
	mkdir "$HOME/first"; mv "$base/back" "$base/releases/$REV" "$HOME/first/"
	bash "$kit/cc-swap.sh" "$REV" "$WANT"
	same "台帳の世代" "$(epoch)" "$was"; same "鍵" "$(keys)" "$key"
	LIMIT_MB=192 bash "$kit/cc-check.sh" "$REV"
	bash "$kit/measure.sh" new-again
	;;
open) # つないだ後と同じ数の口を開けて測る。手で書く形の偽の資格なので、Cernere には届かない
	cp -p "$base/try/concordia.env" "$HOME/env.keep"
	printf 'CONCORDIA_CERNERE_%s=fake-for-this-test\n' PROJECT_KEY CLIENT_ID CLIENT_SECRET >> "$base/try/concordia.env"
	cold
	systemctl --user restart "$unit"
	for _ in $(seq 75); do [ "$(code "$cc/v1/health")" = 200 ] && break; sleep 0.2; done
	for port in 11211 11240 11241 11242; do same "$port 番" "$(ss -Hltn "sport = :$port" | awk '{print $4}')" "127.0.0.1:$port"; done
	outside=(-H 'Host: cc-nexus.ai-run-do.com' -H 'cf-connecting-ip: 192.0.2.7')
	json=(-X POST -H 'content-type: application/json' -d '{}')
	up=(--http1.1 -H 'Connection: Upgrade' -H 'Upgrade: websocket' -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==')
	same "中身の無い申請" "$(code "${outside[@]}" "${json[@]}" http://127.0.0.1:11240/federation/join)" 400
	same "Origin の付いた申請" "$(code "${outside[@]}" "${json[@]}" -H 'Origin: https://evil.example' http://127.0.0.1:11240/federation/join)" 403
	same "申請の口の、ほかの道" "$(code "${outside[@]}" http://127.0.0.1:11240/joins)" 404
	same "偽の資格の WSS" "$(code "${outside[@]}" "${up[@]}" -H 'Authorization: Bearer fake' -H 'x-concordia-site-id: dots' http://127.0.0.1:11241/federation/ws)" 401
	same "WSS の口の、ほかの道" "$(code "${outside[@]}" http://127.0.0.1:11241/joins)" 404
	bash "$kit/measure.sh" open
	for _ in 1 2; do node "$kit/load.mjs" 16000 > /dev/null; bash "$kit/measure.sh" open-load-end; done
	sleep 20; bash "$kit/measure.sh" open-quiet
	cp -p "$HOME/env.keep" "$base/try/concordia.env"
	systemctl --user restart "$unit"
	for _ in $(seq 75); do [ "$(code "$cc/v1/health")" = 200 ] && break; sleep 0.2; done
	bash "$kit/cc-doors.sh" closed
	;;
guard)
	systemctl --user stop concordia-try-guard.timer
	MIN_MEM_MB=99999999 "$base/bin/guard.sh"; systemctl --user is-active "$unit"
	MIN_MEM_MB=99999999 "$base/bin/guard.sh"
	test "$(systemctl --user is-active "$unit" || true)" = inactive
	systemctl --user start concordia-try-guard.timer "$unit"; sleep 2
	curl -fsS "$cc/v1/health"; echo
	bash "$kit/cc-stop.sh"
	;;
esac
