#!/bin/bash
# 動いている Cc を、同じデータと鍵のまま新しい版に替える。だめなら自分で前の版に戻す。
# 使い方: bash cc-swap.sh <コミット40桁> <concordia.tar.gz の SHA-256>
set -euo pipefail
umask 077
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
REV=${1:?コミットの40桁が要る}
WANT=${2:?concordia.tar.gz の SHA-256 が要る}
fail() { echo "NG: $1"; exit 1; }
[[ $REV =~ ^[0-9a-f]{40}$ && $WANT =~ ^[0-9a-f]{64}$ ]] || fail "コミットか SHA-256 の形が違う"
kit=$(cd "$(dirname "$0")" && pwd)
base=$HOME/concordia
in=$base/incoming/$REV
rel=$base/releases/$REV
env=$base/try/concordia.env
unit=concordia-try.service
file=$HOME/.config/systemd/user/$unit
free_mb() { awk '/^MemAvailable:/ {print int($2 / 1024)}' /proc/meminfo; }

# 1 見る。ここで止まれば何も変わっていない
for need in ss curl python3 sha256sum ldd; do command -v "$need" > /dev/null || fail "$need が無い"; done
[ "$(uname -m)" = aarch64 ] || fail "aarch64 の機械ではない"
systemctl --user is-active --quiet "$unit" || fail "今の Cc が動いていない"
old=$(sed -n 's/^EXCUBITOR_SERVICE_VERSION=//p' "$env")
[[ $old =~ ^[0-9a-f]{40}$ && $old != "$REV" ]] || fail "今の版が読めないか、もう新しい版"
[ "$(grep -c "/releases/$old/concordia\$" "$file")" = 1 ] || fail "起動の設定の形が違う"
if grep -qE '^(CERNERE_URL|CONCORDIA_(WEB_PUBLIC_HOST|FEDERATION_.*|EVENT_FEED|CERNERE_.*))=' "$env"; then fail "足す設定がもうある"; fi
[ ! -e "$rel" ] || fail "$rel がもうある"
[ ! -e "$base/back" ] || fail "$base/back がもうある"
mem=$(free_mb)
[ "$mem" -ge 400 ] || fail "空きメモリが ${mem} MB。400 MB 要る"
disk=$(df -Pm "$HOME" | awk 'NR == 2 {print $4}')
[ "$disk" -ge 2048 ] || fail "ディスクの空きが ${disk} MB。2048 MB 要る"
for port in 11240 11241 11242; do if ss -Hltn "sport = :$port" | grep -q .; then fail "$port 番がもう使われている"; fi; done
about=$(curl -fsS -m 5 http://127.0.0.1:8086/api/auth/service-connect/about) || fail "Cernere が自動接続の版ではない"
[[ $about == *'"https://cr.ai-run-do.com/connect"'* ]] || fail "Cernere のつなぐ画面の場所が違う"
routes=$(curl -fsS -m 5 http://127.0.0.1:20241/config) || fail "トンネルの道が読めない"
[[ $routes != *'"cc.ai-run-do.com"'* ]] || fail "cc の道がもうある。替える前に開けてはいけない"

# 2 広げる。今の Cc は動いたまま
cd "$in"
sha256sum -c SHA256SUMS
echo "$WANT  concordia.tar.gz" | sha256sum -c -
grep -qF "\"revision\": \"$REV\"" MANIFEST.json || fail "MANIFEST.json のコミットが違う"
grep -qF '"arch": "arm64"' MANIFEST.json || fail "ARM64 の物ではない"
mkdir "$rel"
tar -xzf concordia.tar.gz -C "$rel"
if ldd "$rel/concordia" | grep 'not found'; then fail "部品が足りない"; fi
mkdir "$base/back"
cp -p "$env" "$base/back/concordia.env"
cp -p "$file" "$base/back/$unit"

# 3 替える
began=$(date +%s%N)
systemctl --user stop concordia-try-guard.timer "$unit"
sed -i "s#/releases/$old/#/releases/$REV/#; s#^EXCUBITOR_SERVICE_VERSION=.*#EXCUBITOR_SERVICE_VERSION=$REV#" "$env"
cat >> "$env" <<'EOF'
CONCORDIA_WEB_PUBLIC_HOST=cc.ai-run-do.com
CERNERE_URL=http://127.0.0.1:8086
CONCORDIA_FEDERATION_LISTEN=1
CONCORDIA_FEDERATION_LISTEN_PORT=11242
CONCORDIA_FEDERATION_ENTRANCE_URL=https://cc-nexus.ai-run-do.com
CONCORDIA_FEDERATION_ENTRANCE_PORT=11240
CONCORDIA_FEDERATION_ENTRANCE_WS_PORT=11241
CONCORDIA_EVENT_FEED=1
EOF
sed -i "s#/releases/$old/concordia\$#/releases/$REV/concordia#" "$file"
back() {
	journalctl --user -u "$unit" -n 20 --no-pager -o cat || true
	echo "NG: $1。前の版に戻す"
	ROUTE_CHECKED=1 bash "$kit/cc-back.sh" || true
	exit 1
}
systemctl --user daemon-reload || back "設定が読めない"
systemctl --user start concordia-try-guard.timer "$unit" || back "起動しない"
up=
for _ in $(seq 75); do
	if [[ $(curl -fsS -m 2 http://127.0.0.1:11211/v1/health 2>/dev/null) == *"\"version\":\"$REV\""* ]]; then up=yes; break; fi
	systemctl --user is-active --quiet "$unit" || break
	sleep 0.2
done
[ "$up" = yes ] || back "新しい版が答えない"
echo "止まっていた時間: $((($(date +%s%N) - began) / 1000000)) ミリ秒"
bash "$kit/cc-doors.sh" closed || back "口の様子が違う"
mem=$(free_mb)
[ "$mem" -ge 400 ] || back "替えた後の空きメモリが ${mem} MB"
echo "OK: ${old:0:8} から ${REV:0:8} に替えた。空きメモリ ${mem} MB。外へは開いていない"
