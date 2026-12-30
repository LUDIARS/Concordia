# 12/29 結合向け認証契約案　Cr を認証基盤とする

**共有境界**　Cr が認証・委譲・失効、Ex が各プロセスの起動環境、Cc が実行時の資格の取得と一時的な受け渡し、各サービスが検証と認可を担う。LLM・UI は資格を扱わない。認証・権限・人の承認は別々に成立させる。既存の閉じた経路を開かない。下記の短命委譲は Cr に登録された適格な主体・宛先・操作に限る。

## 照合したコード

|基点|確認した契約|
|---|---|
|Cr Cernere b8046dea1e03a5a2a5ffd9d6b1dec03c3f9fdb19、以下 server/src/ 相対|app.ts:559–566、http/composite-service-handler.ts:34–37,42–78 は /api/auth/service/:action に bind/check/revoke、同一サービスの authorize/consume とサービス間の delegate/consume-delegation を区別。auth/composite-session.ts:36–41 は対象 audience と grant を照合。auth/user-session-state.ts:47–67、redis.ts:42–49,67–79 は現行世代と失効・期限を確認。|
|同 Cr|http/composite-delegation-handler.ts:18–49,51–67 は source session、双方の policy、登録 audience、世代、同意、操作を束縛。期限は元の期限と発行から30秒の早い方。発行時に grant/requestId を予約。消費側は自分の資格で Cr に照会。auth/composite-delegation-policy.ts:13–36 で失効・同意版を再検査。auth/action-proof.ts:49–70 で一回消費。auth/paseto.ts:135–149,175–197,240–264 は現行・旧検証鍵、project token の既定15分と audience 検証。15分を委譲に流用しない。|
|Ex Excubitor 81e54ee47c7fdb48e2b22060993c711ae5d773a0|src/service-runner.ts:15–23、src/local-control/supervisor.ts:93、src/process/manager.ts:366–369、src/process/cernere-launch-credential.ts:103–129,150–169。指定されたサービスでは起動単位で Cr と連携し、再試行は同じ launch ID。子環境から発行用資格を除き対象用を注入。設定なしの分岐は環境のコピーなので、親からの過剰継承防止を別途検査する。Cc への設定適用状況は未確認。|
|Cc #25 c3c803a6fbceb6fd2dfdf0662e03ba587c3f9120、native/src/ana/ 相対|engine/types.hpp:38–42、engine/dispatch.cpp:70,127 の DelegationVault::proof(person,pin,project) は揮発。surface/runtime.cpp:22–27,64 では NoDelegation。wire/wire_provider.hpp:22 と同 cpp:38–43 の service_auth(operation) は空なら送らない。wire/tls_server.cpp:154–165 は資格をハンドラへ渡す。非空だけで本人確認済みとはいえない。spec/feature/ana-cc.md:36,41,111–113 は U11 のセッション主体と U16 の実サービス承認付き書込を閉じている。|
|Nexus ee61ca594fdf44497930c71fc814820491994cd2|README.md:36–43、native/src/runner/session.cpp:52,121。自動実行は runner 側の組織資格と信頼判定が必要。Cc からモデルの API 鍵を送らない。認証失敗・失効・置換は継続不可。|

## 合成試験前に固定する手順

1. **配置**　各サービス所有の起動カタログと Ex の登録済み環境参照を使う。サービス別に Cr 接続先、信頼設定、自サービス専用の起動資格だけを許可リストで注入する。親のマスター、他サービスの秘密、LLM 用資格を除外する。引数、作業ファイル、ビルド成果物、環境一覧、子エージェント、ダンプに複製しない。許可リストや分離を保証できない実行先は起動対象から外す。既存環境は変更しない。
2. **主体**　Cloud/local 共通に Cr の現行 session、本人と代理関係、project、操作権と同意を照合。モデル名やファイルは認証根拠にならない。人の判断が必要なら各サービスが承認者、版、対象 digest、期限、取消を独立検証する。Cr の同意だけではこの承認を満たさない。U11 の型・U16 の検証口が未確定なら拒否。無人のサービス主体にユーザー委譲を偽装しない。
3. **送信直前**　Cc は不変の実行文脈を構成する。issuer、送受サービスと登録 audience、tenant/project、主体と session 世代、run/step、flow と版・digest、操作、入力 digest、承認参照と版、期限、論理冪等キーを含める。宛先ごと・操作ごとに独立。既存 HTTP の場合、Cr の delegatedOperationSchema (auth/composite-delegation-store.ts:10–25) にある action/method/path/resource/contentDigest/headersDigest/requestId を厳守。path=resource は登録済みの正規値。実行文脈は対象との合意済みの正規リクエスト本文に含めて digest に束縛する。自由なヘッダー・URL や未定義 claim を足さない。照合不能なら停止。
4. **未接続の区間**　ANA の既存 service_auth に自サービスの証明、subject_auth に必要な本人委譲を載せる構想。現行 callback だけでは run/step・本文・承認を指定できない。呼出し単位の不変文脈を受ける提供者と Cr によるバイナリ操作の正規対応が必要。HTTP の架空パスに置き換えない。Cr 側と受け手の合意なしに発行せず、数値 ID も付与しない。Cc は検証済み接続で取得した一回分だけを揮発保持し、完了・失効・切断時に破棄する。
5. **受信**　受け手が service の正当性、宛先、要求から再計算した全束縛、自身の ACL、承認を確認し、自分の資格で Cr の consume-delegation を通す。消費直前にも世代・失効を確かめる。許可済みの一操作に限りローカルの冪等台帳で受付を確定。後段は別途最小権限で再認証。受け手を変えて転送しない。ReportEvent、購読、結果照会、cancel もそれぞれ独立に検証する。
6. **再試行**　論理キーを維持し、Cr の requestId は発行試行ごとに区別する。消費前の失効・期限切れは再認証し直し、未受理確認後だけ新しい試行を許す。送信後不明、Cr 消費と業務受付の間の中断は照合待ち。受け手への権限付き状態照会と台帳照合を優先し、未処理を証明できない間は再実行しない。鍵更新は Cr の公開検証鍵と現行世代に従う。未知の鍵は信頼済み経路から一度再取得後も不明なら拒否。緊急失効は旧鍵の猶予より優先。時計不確実・Cr 障害は新規受付を閉じ、復旧時も権限再検査。ポーリング復帰で認可を省略しない。
7. **記録**　監査には非秘密の相関、run/step、宛先、操作、判定分類、検証日時、承認版、照合結果のみ。資格・ヘッダー・Cookie・環境値・生エラー・生リクエストはキュー、台帳、結果、トレース、LLM に保存しない。認証待ち、権限拒否、承認待ち、観測不能は別理由として保持。cancel 要求と cancelled 確定、failed、timed_out を区別する。

**12/29 必須判定**　Cr 担当が対象操作と双方の登録・失効・世代、Ex が最小注入と子環境隔離、Cc が実行文脈と揮発引渡し、提供側が独立消費・承認・二重実行防止、UI が伏字と待機状態を確認する。合成資格の比較試験だけでは実結合に合格しない。実資格の取得、移動、照会、設定変更は行っていない。
