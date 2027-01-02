#!/bin/bash
# 段3: 運んだ Cc を確かめて広げ、設定を置く。起動はしない。使い方: bash cc-place.sh <コミット40桁> <concordia.tar.gz の SHA-256>
set -euo pipefail
umask 077
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
REV=${1:?コミットの40桁が要る}
WANT=${2:?concordia.tar.gz の SHA-256 が要る}
fail() { echo "NG: $1"; exit 1; }
[[ $REV =~ ^[0-9a-f]{40}$ && $WANT =~ ^[0-9a-f]{64}$ ]] || fail "コミットか SHA-256 の形が違う"
base=$HOME/concordia
in=$base/incoming/$REV
rel=$base/releases/$REV
units=$HOME/.config/systemd/user
[ "$(uname -m)" = aarch64 ] || fail "aarch64 の機械ではない"
free=$(df -Pm "$HOME" | awk 'NR == 2 {print $4}')
[ "$free" -ge 2560 ] || fail "ディスクの空きが ${free} MB。2560 MB 要る"
mem=$(awk '/^MemAvailable:/ {print int($2 / 1024)}' /proc/meminfo)
[ "$mem" -ge 400 ] || fail "空きメモリが ${mem} MB。400 MB 要る。置かずに止まる"
[ ! -e "$rel" ] || fail "$rel がもうある"
[ ! -e "$base/try" ] || fail "$base/try がもうある"
for name in concordia-try.service concordia-try-guard.service concordia-try-guard.timer; do
	[ ! -e "$units/$name" ] || fail "$units/$name がもうある"
done
cd "$in"
sha256sum -c SHA256SUMS
echo "$WANT  concordia.tar.gz" | sha256sum -c -
grep -qF "\"revision\": \"$REV\"" MANIFEST.json || fail "MANIFEST.json のコミットが違う"
grep -qF '"arch": "arm64"' MANIFEST.json || fail "ARM64 の物ではない"
mkdir -p "$base/releases" "$base/bin" "$base/try/data" "$base/try/epoch" "$units"
mkdir "$rel"
tar -xzf concordia.tar.gz -C "$rel"
if ldd "$rel/concordia" | grep 'not found'; then fail "部品が足りない"; fi

cat > "$base/try/concordia.env" <<EOF
CONCORDIA_MODE=org
CONCORDIA_HOST=127.0.0.1
CONCORDIA_PORT=11211
CONCORDIA_DB_PATH=$base/try/data/concordia.db
CONCORDIA_DB_CREATE=1
CONCORDIA_LOCAL_SECRETS_DIR=$base/try/keys
CONCORDIA_SESSION_RUNS=1
CONCORDIA_SESSION_RUN_EPOCH_PATH=$base/try/epoch/session-run.epoch
CONCORDIA_WEB_DIST=$rel/web
CONCORDIA_EXCUBITOR_URL=http://127.0.0.1:9
CONCORDIA_MEMORIA_URL=http://127.0.0.1:9
EXCUBITOR_SERVICE_VERSION=$REV
EOF

cat > "$base/bin/guard.sh" <<'EOF'
#!/bin/sh
# 試しの Cc だけを止める見張り。ほかのサービスには触れない
set -u
unit=concordia-try.service
min_mem_mb=${MIN_MEM_MB:-200}
min_disk_mb=${MIN_DISK_MB:-1536}
max_try_mb=${MAX_TRY_MB:-300}
count_file="${XDG_RUNTIME_DIR:?}/concordia-try-guard.count"

systemctl --user is-active --quiet "$unit" || { rm -f "$count_file"; exit 0; }

mem=$(awk '/^MemAvailable:/ {print int($2 / 1024)}' /proc/meminfo)
disk=$(df -Pm "$HOME" | awk 'NR == 2 {print $4}')
used=$(du -sm "$HOME/concordia/try" 2>/dev/null | awk '{print $1}')

stop() {
	echo "guard: stop $unit: $1 (mem=${mem}MB disk=${disk}MB try=${used}MB)"
	systemctl --user stop "$unit"
	rm -f "$count_file"
	exit 0
}

[ "${disk:-0}" -lt "$min_disk_mb" ] && stop "disk is short"
[ "${used:-0}" -gt "$max_try_mb" ] && stop "the trial folder is too large"
if [ "${mem:-0}" -lt "$min_mem_mb" ]; then
	count=$(( $(cat "$count_file" 2>/dev/null || echo 0) + 1 ))
	[ "$count" -ge 2 ] && stop "memory is short twice in a row"
	echo "$count" > "$count_file"
else
	rm -f "$count_file"
fi
exit 0
EOF
chmod 700 "$base/bin/guard.sh"

cat > "$units/concordia-try.service" <<EOF
[Unit]
Description=Concordia control (trial, empty data)

[Service]
Type=exec
WorkingDirectory=%h/concordia/try
EnvironmentFile=%h/concordia/try/concordia.env
ExecStart=%h/concordia/releases/$REV/concordia
Restart=no
TimeoutStopSec=30
UMask=0077
NoNewPrivileges=yes
MemoryAccounting=yes
MemoryHigh=128M
MemoryMax=192M
MemorySwapMax=0
OOMScoreAdjust=900
CPUQuota=50%
CPUWeight=20
Nice=10
TasksMax=128
LimitNOFILE=1024
LimitFSIZE=256M
LimitCORE=0
LogRateLimitIntervalSec=30s
LogRateLimitBurst=200
EOF
cat > "$units/concordia-try-guard.service" <<'EOF'
[Unit]
Description=Stop the Concordia trial when this machine runs short

[Service]
Type=oneshot
ExecStart=%h/concordia/bin/guard.sh
EOF
cat > "$units/concordia-try-guard.timer" <<'EOF'
[Unit]
Description=Check the Concordia trial every 30 seconds

[Timer]
OnActiveSec=30s
OnUnitActiveSec=30s
AccuracySec=5s
EOF
systemd-analyze --user verify "$units/concordia-try.service" "$units/concordia-try-guard.service" "$units/concordia-try-guard.timer"
du -sh "$base"; df -h "$HOME"
echo "OK: 置いた。起動はしていない"
