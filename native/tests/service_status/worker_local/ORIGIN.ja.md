# AWS親CcとExの配備前判定

2026-12-30時点。現行版は切替不可。EC2に置く製品は親CcとExだけ。子は環境ごとに独立した実行ファイルとして配布し、Muse担当が専用target、ファイル名、引数、対応OS、署名と更新方式を確定する。親の起動引数で子に切り替える契約はない。試験用Pythonプロセスを配備しない。

## ビルド境界

|対象|確認した入口と依存|不足|
|---|---|---|
|Cc 372072fcf1d5769a03c23e66f269ef7aae873109|excubitor.catalog.yaml の concordia は Concordia 直下で node dist/server.js、Nodeとbetter-sqlite3等。既定127.0.0.1:11111、GET /health のservice=concordia、ok=true、halted_loops空、build_staleも確認。autostart無効、restartなし|本社用管理・拠点間・artifact設定をEC2に転用しない。7件一括起動禁止|
|Cc native|native/CMakeLists.txt の concordia（Windowsは.exe）、native/src/main.cpp の main() は引数なし、127.0.0.1:11111、GET /v1/health。C++20、Lapilli、Lorica、OpenSSL、Boost、SQLite|Nodeと同時bind不可。親の正式Cr接続と配信APIの実装・カタログ統合が必要|
|子Cc|[Muse契約](pair/MUSE.ja.md) と [外部境界](pair/EXTERNAL.ja.md)。制御は子から外向き。端末UIはloopback限定|mainと#29 c2a04317に専用target未確認。既存control-worker、cost-worker、試験lab.pyは対象外|
|Ex 81e54ee47c7fdb48e2b22060993c711ae5d773a0|native/CMakeLists.txt の excubitor-supervisor [--service-name=NAME] [--port=PORT] と excubitor-backend [--service] [--node=PATH]。後者は17332、Node dist/server.jsを内部起動、/health はキャッシュあり。Lapilli、OpenSSL、SQLite、yaml-cpp、Windowsはws2_32等。excubitorctl と ex-native はツール|scripts/install-service.sh はNode dist/service-runner.jsを登録。実機がどちらか先に確認。二重監督禁止|

両repoのActions直近100件でLinux x64とWindows x64の成果物名を確認。Ex配布候補71343cfaと現mainを区別する。Linux ARM64、Windows ARM64、macOSと子専用配布は未確認。Cc v3.1.0、Ex v1.6.0のReleaseに添付バイナリなし。Canalis v0.9.0もlinux-x64/windows-x64のみでNotion更新のARM64互換未確認。

隔離確認ではCcのNode版をnpm run build後、別空ディレクトリにdist、web/dist、packageとlock、ローカル依存を揃え、linux arm64向けproduction依存を展開。QEMU aarch64 + glibc + ARM64 Node 24.22.3でbetter-sqlite3のメモリDB（SQLite 3.53.4）と合成依存のbuildApp().request('/health')が200、concordia、ok=true。実待受、全起動、ネイティブ親、実機、Exとの結合は未検収。配布には両製品とも固定ソースから対象アーキで正規ビルドし、ELF Machine、共有ライブラリ、Node addon、SBOM、署名・SHA、実機上の起動試験を確認する。

## 配置調査だけを行うコマンド

本人の既存接続で実施。環境変数、プロセス引数、設定本文、ログ原文は共有しない。空欄は不在と断定しない。

```sh
uname -sm
systemctl list-units --type=service --all --no-pager --no-legend | awk 'tolower($1) ~ /concordia|excubitor/ {print $1,$3,$4}'
systemctl list-unit-files --type=service --no-pager --no-legend | awk 'tolower($1) ~ /concordia|excubitor/ {print $1}' |
while read -r unit; do
  systemctl show "$unit" -p Id -p FragmentPath -p WorkingDirectory -p MainPID
done
if command -v docker >/dev/null; then
  docker ps -a --format '{{.Names}} {{.Image}} {{.State}}' | grep -Ei 'concordia|excubitor'
fi
```

## 入口と切替判定

1. cc.ai-run-do.com → Cloudflare DNS/Access → CloudFront無料プラン → EC2のカスタムHTTPSオリジン443。cc-origin.ai-run-do.comは候補。Viewer側ACM us-east-1発行済みとSAN一致、オリジン側の独立した信頼チェーンとSNI一致を確認する。VPC originとCloudFrontアクセスログを前提にしない。
2. CloudFront origin-facing送信元制限に加え、専用オリジンヘッダーを上書きして受信側で照合。直アクセス、別distribution、Access JWT欠落・aud不一致・期限切れを拒否する。正規Hostだけ許可し、偽装転送ヘッダーを破棄。TLS終端後は固定経路だけをloopbackの親へ転送。Exや11111–11114を外部公開しない。内部SFPCセッションを透過中継しない。
3. キャッシュ無効、必要なGET/POSTだけ許可。Authorizationが落ちないポリシー（例 AllViewerExceptHostHeader と転送先でのヘッダー制限）、Idempotency-Key、If-None-Match、WebSocketのUpgradeとSec-WebSocket-*を実測する。Access、Cr、業務ごとの本社grantを独立検証。Cf-Rayは接続相関のみ。親はsession、request、run、seq、結果を記録。資格・本文は保存しない。Cloudflareログ到達は別途検収。
4. main審査・正式配布・現物照合後、現版と設定・整合DBを退避し復元試験。隔離でExを先に検収し、loopback、無認可拒否、登録済み試験サービスの一重起動と停止を確認。次に親のhealth、WSS、切断時の即応短poll、差分再送、重複排除、本社断で実行ゼロ、復帰後一回だけ実行を検査。Comet、長poll、SSEは禁止。
5. 旧Tunnelは維持。切替は別承認。異常時は新規受付を止め、実行中と未ACKを照合し、旧入口と直前の検証済み版へ戻す。DB世代差や未反映書込みがあれば自動復元せず照合。旧経路のhealthと二重実行なしを再確認。実際のunit、コンテナ、パスと復旧点が確定するまで停止・置換コマンドは発行しない。

[CloudFront WebSocket](https://docs.aws.amazon.com/AmazonCloudFront/latest/DeveloperGuide/distribution-working-with.websockets.html) ・ [Origin request policies](https://docs.aws.amazon.com/AmazonCloudFront/latest/DeveloperGuide/using-managed-origin-request-policies.html) ・ [RFC 6455](https://www.rfc-editor.org/rfc/rfc6455) ・ [RFC 9110](https://www.rfc-editor.org/rfc/rfc9110)
