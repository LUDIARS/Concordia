# Concordia の単一ワークフロー受付と dots 通知　12/27 隔離検収

**判定は合成試験まで合格、製品結合は未達。** Cc のワークフロー、dots への指令、Cloud 受付、LLM への返送は別の境界を持つ。今回の成果は接続候補を試験するための独立した枝。既存画面、製品ソース、共有設定、外部公開、HQ、本番、実指令には変更なし。実稼働中の MCP クライアントを想定した試験であり、休眠 dots の公式 wake は未確認。**従来の10分監視を維持する。**

[単一起動と UI 契約](CONTRACT.ja.md) を 34029c7、初期名を 5d47961、3件目を 39e99c3、[認証境界](AUTH.ja.md) を 366fb0d でそれぞれ対象試作に先立ち固定。各 SHA は本枝内。通知と台帳の初期試作は設計先行指示の前に着手済み。

## 先に解く依存と受入条件

|日程・担当|必要な入力|通過条件と現状|
|---|---|---|
|27日 Cc / UI|既存 ANA と全名→内部名の対応表、各担当の3定義|#25 の実 Engine と SQLite で個別受付・再送・判断・再読を確認。既存 UI は別担当。実定義、版比較と受付の原子性、認証された HTTP、マクロ/ミクロ、AI 種別、実画面の証拠は未確認。|
|28日 Cc / 基盤|承認された統合 SHA、旧指令 API の提供者、Cr の委譲・受け手・承認、Ex の設定責任|旧 GET/ACK/result の互換試験、U11/U16、Nexus brief、起動権限、実サービスの検証器を確定。C++ の移植やカタログの再作成は不要。|
|28日 dots / Cloud / 呼出元|正式な購読・wake の可否、同じキーで起動受付を照会する契約、対象セッションを限定する受領・復帰の証跡|休眠からの実受領が確認できない間はポーリング継続。照会不能時は再起動せず保留。SFPC の戻り先と権限を接続できるまでは LLM 自動再開を開かない。|
|29日 全体結合1回|上記の独立候補を同じ版に固定|最低1件で本人→検証→明示開始→永続 Pending/run ID→権限照合→既存受付→終端保存→同じ本人の再照会まで追跡。切断・重複・失効も検査。実起動や本番切替には別途許可が必要。欠けた区間を合格にしない。|
|30–31日|29日の失敗一覧と再現ログ|原因別に修正し同じ条件で再検収。実装ワークは審査済み HEAD、正規搬送 receipt、Revisor 審査版・テストと許可、正規 squash、対象 remote/ref と観測 tip の祖先関係の証跡が揃うまで未完。|

## 何がつながっているか

- Concordia main `83e94ec7dcf4b48b9ff4c443945e0e509d122aa6` は #11 由来の native を含む。package.json の start は Node。native/CMakeLists.txt:10,28 は C++20。#24 `e84a2aaffb31bb2d81388263f43ad7d8863be33c` と #25 `c3c803a6fbceb6fd2dfdf0662e03ba587c3f9120` は C++23。いずれの SHA も再照合済み。後者は試験に読み出した候補。既存 PR への書込みなし。
- main の src/api/agent-instructions.ts:62–80,90–132、src/agent-instructions/instruction-service.ts:118–161,226–266,287–291、src/db/agent-instructions-repo.ts:101–107,141–151 が指令の入口。公開鍵の照合だけでは agent の本人性を確定できない。ローカル限定の発行と個別取得は拡張しない。#22 仕様候補 `fe97d6a5ced05a17f8c5af359e48734407d5c3be` spec/interface/requests.md:888–959 に GET/ACK/result があるが、#25 native/src/http/not_ported_routes.cpp:66–68 に sessions と instructions/history の代替応答があり、native/src に同等の指令一式を確認できなかった。旧入口を C++ へ切替可能とは判定しない。
- Lictor `3ea1284d23af271b1c5da923e46f2dffe484ff5e` の excubitor.catalog.yaml、cpp/src/concordia_session.cpp:39 以降、spec/interface/concordia-client.md:11–21 に Lictor→Cc の直接セッション登録と WS。仕様の 404 記述は過去候補。別の Rector は確認できない。Nexus は独立した runner。Cc native/src/federation/protocol.cpp:187,194,243 に task-claim/assign/result-ack、#25 native/src/ana/connect/agent_runs.hpp:1–8,26–27 に nexus の agent.task.run。永続受付後の配布はメモリで、消失は不明、実行中 cancel 非対応。Lictor→Nexus→Cc の一貫した往復も本社ログも未確認。
- #25 native/src/ana/surface/config.cpp:175–182、routes.cpp:139–185,272–279,301,317–332、views.cpp:50–51、engine/engine.cpp:121–162 を再利用対象にする。POST /v1/ana/runs の実応答形は run と existing。実際の status が既に waiting_person でも初回の受付を pending と投影できる。GET /v1/ana/runs/{id} には LLM ごとの宛先保護を別途確認する必要がある。startKey の既存照合に依存せず、同じ鍵の別主体・別定義・別入力を前段で拒否する。状態は Cc、ゴール・前提・達成条件は Actio が正本。
- Celeritas `2405d561a5146c506f61eb22b45f1e1ea63912c4` spec/design.md:163 と AIFormat `7a4a70acec452ccc5037dc9cce1e99534d229775` protocol/stateful-process-chain.md:80–86,105–122,226–232,269–275 を根拠に既存 ChainClient/ReadChain を優先。#25 spec/feature/ana-cc.md:143–154,194–209 の合成投影と製品配線は区別する。実際の SFPC push は Envelope。今回の MessageChannel は受信処理を起こす合成信号だけで、通信プロトコルを追加しない。実運用は認証済みサービス・chain・call 単位の衝突検出、最新正当セッションへの束縛、afterSeq 差分を使う。保持切れは CHAIN_GONE とし自動再発行しない。

## 通知と受付の設計

1. Cc の発行と宛先別 outbox (id,seq) を同じトランザクションで保存する。コミット後だけ通知。既存 instruction-events.ts:1–6 のメモリ通知に永続性を仮定しない。受信側は tenant、主体、宛先、購読世代を独立に検査する。切断時は再認証後に購読を張り直してから差分を読む。通知から作業内容・命令・宛先を組み立てない。
2. 現行 src/mcp/*-server.ts の5サーバは 0.1.0 の stdio tools、tools/concordia-hook-mcp.mjs は 1.0.0。src/orbis/mcp-client.ts:16,31 は別用途。ロック済み SDK 1.30.0 の最新対応版は 2025-11-25。[旧 resources](https://modelcontextprotocol.io/specification/2025-11-25/server/resources) は initialize 後に resources.subscribe 能力がある場合だけ resources/subscribe。tools のみなら購読しない。旧 HTTP の再送 ID も対応が確認できた場合に限る。
3. [2026-07-28 版選択](https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning)・[discover](https://modelcontextprotocol.io/specification/2026-07-28/server/discover)・[transports](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports)・[Streamable HTTP](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/streamable-http)・[購読](https://modelcontextprotocol.io/specification/2026-07-28/basic/patterns/subscriptions)・[resources](https://modelcontextprotocol.io/specification/2026-07-28/server/resources) を照合。現代版は要求ごとの版・能力と HTTP ヘッダーを照合し、版非対応 -32022 は共通版だけを再選択。POST subscriptions/listen の SSE で resourceSubscriptions に固定 URI を指定。先頭の notifications/subscriptions/acknowledged と subscriptionId、フィルタを確認する。notifications/resources/updated の URI から resources/read で id と順序だけ取得。旧 GET SSE や Last-Event-ID に依存しない。stream.mjs は一部のフレームだけを試すループバック実装。
4. 重複と逆順を除外し受信箱とカーソルを同時保存。飛び番では進めない。試験では直近128件、実用には保持窓を超えた際の権限付きスナップショットと再同期位置が必要。通常の `GET /v1/instructions?agent=dots&limit=5` を継続。空振り、同時通知、回線断でも指令 API を正本にする。試作は単一 worker、1回32ページ上限。処理中の再通知は次回監視で回収。先頭5件が保留なら黙って ACK せず運用側へ詰まりを報告する。
5. 既存許可の card_triage は合成試験では保留。run_task は固定の無作用データに限り事前承認・内容一致・期限を確認。ACK 意図を保存し、初回202/同じ再送200を確認後、失効を再検査。409 終端と404 別宛先では停止。ACK は実行・結果と分ける。30分後の再配信でも同じ受付へ戻す。src/cloud-work/submission.ts:23–76 の reserve を経て mock が submitted を記録した位置だけを admitted と呼ぶ。応答喪失時は同じキーで照会し、不明なら保留。承認の期限切れ・失効後も照会だけは続け、新しい ACK と起動は行わない。result は同一再送200、異なる終端409。指令側の状態と ANA の cancelled、failed、timed_out を混同しない。
6. 利用可能な正式イベントソースに Cc 購読で休眠 dots を起こす契約は見つからなかった。稼働中クライアントの SSE を wake の証明には使えない。内部 URL、他サービス、外部公開、独自 Webhook による迂回は行わない。

## 実測　合成データのみ

10分周期で一様到着・空きあり・遅延なしなら次回確認まで平均300秒、最長は約600秒。滞留や停止があれば超え得る。以下は **100 ms 周期に短縮した試験**。各方式180枠、120件、同一の到着位相。値は ms の p50 / p95、nearest rank。実サービスの短縮秒数は算出できない。

|方式|発行→保存|保存→信号受信|保存→GET読取|受信→認可|認可→ACK|ACK→模擬受付|保存→模擬受付|発行→模擬受付|
|---|---|---|---|---|---|---|---|---|
|定期|4.917 / 14.971|43.952 / 86.375|43.952 / 86.375|2.401 / 9.575|3.863 / 15.200|6.783 / 30.630|66.805 / 111.407|71.872 / 118.113|
|通知のみ|4.070 / 8.543|0.755 / 3.679|9.768 / 23.024|11.240 / 23.931|3.246 / 8.138|6.255 / 17.734|21.996 / 62.171|26.602 / 72.220|
|併用|3.858 / 11.345|0.708 / 2.652|9.655 / 27.377|10.170 / 30.437|2.917 / 10.125|5.028 / 16.302|19.457 / 59.974|23.844 / 69.339|

|方式|プロセス CPU ms / 壁時計比|指令 GET / 空|追加の購読準備 POST / read|
|---|---|---|---|
|定期|2406.750 / 13.370%|180 / 60|0 / 0|
|通知のみ|2840.177 / 15.778%|120 / 0|2 / 120|
|併用|2358.916 / 13.103%|300 / 180|2 / 120|

保存はコミット後フック、定期の受信は GET の完了、通知の受信は SSE の解釈完了。認可は合成承認を保存し照合した時点。併用では通知処理の後に定期 GET を直列実行。約18秒ずつ、準備を除く単一 Node プロセス全体の user+system を測定。送受信、DB、模擬受付が含まれる。単回試験で CPU 優劣は判断できない。併用は待ち時間を減らしたが、空の GET は増えた。通知のみは比較用。起動処理、実作業、実際のプラットフォームの待ち時間は含まない。

### 呼出元への返送

3名称 × 4終端を Cloud/local の模擬主体で検査。初回 MCP は SDK 内のメモリ転送、app は直接関数呼出し。相互の再送は同一 run。各行30件、ms の p50 / p95。結果保存と受信箱は SQLite、再開は別ターンの模擬受付。発行から作業終了までの時間は測っていない。

|主体・初回入口|発行→Pending|結果保存→送出|送出→受信|受信→検証保存|検証保存→模擬再開|結果保存→模擬再開|
|---|---|---|---|---|---|---|
|Cloud MCP|2.497 / 4.442|0.152 / 1.316|0.100 / 1.112|1.247 / 5.922|1.244 / 8.257|3.215 / 10.876|
|Cloud app|1.170 / 4.865|0.148 / 0.401|0.091 / 0.208|1.182 / 4.381|1.486 / 4.517|3.395 / 8.889|
|local MCP|2.229 / 6.309|0.133 / 0.422|0.087 / 0.391|1.172 / 5.698|1.184 / 2.970|2.896 / 7.920|
|local app|1.211 / 2.291|0.139 / 0.501|0.084 / 0.121|1.553 / 5.923|1.393 / 7.066|3.932 / 10.428|

## 試験と再現

- [C++ 受付](evidence/workflow.log) は #25 の Engine、parse_flow、check_flow、check_values、判断、実 SQLite で実施。[入力例](examples/) は無作用。personal/receipt-total-line は completed、foundation/revisor-test-review は拒否による cancelled、game-testing/ingenium-autoplay は completed。3件とも実状態は初回から waiting_person。実際の業務成功を意味しない。[台帳](evidence/ledger.log) では rollback、重複、再オープンと2+1+0件の回収を確認。
- [指令](evidence/dispatch.log)、[障害再試験](evidence/faults.log)、[返送](evidence/return.log)、[認証](evidence/auth.log) は独立試験。SDK と app のファイルは同一例の厳密一致に制限し、ゲームの証跡と評価は固定ステップを模擬。Cr の19項目の束縛は論理モデル。サービス間認証、実物の資格発行、実ゲーム、実 LINE、実審査、実セッションは含まない。数値ログ取得後に現代版の版非対応応答を修正し、正常経路と障害試験を再実行した。
- リポジトリ根で Node 24.22.3 と hono 4.13.7、zod 3.25.76、tsx 4.23.13、@modelcontextprotocol/sdk 1.30.0 をテスト専用に用意する。#25 の git object と、DEPS 配下に lapilli f4aa7d5595478b1ff5208d9cd588f51432df95fb、lorica cab4f12086e30484f249d1b4aa479bf7cdec13a9、deps/include/nlohmann/json.hpp 3.11.3、deps/usr/include/sqlite3.h 3.46.1 が必要。Linux g++ 14.2 C++23、OpenSSL、libsqlite3.so.0 で対象部だけをビルドした。製品全体の CMake/CTest・起動確認は未実施。

```sh
cd research/dots-mcp
bash native-test.sh
bash workflow-test.sh
LAB_RAW=1 node --import tsx test.mjs --bench
LAB_RAW=1 node return-path.mjs
node auth-test.mjs
node verify.mjs
```

verify.mjs は同梱の生値から計7群の件数、重複、区間和、p50/p95 を再計算する。配布物は独立候補。src/work-submission/submission-route.ts:60–67 と main の Revisor-Local-PR 記録を考慮し、正規搬送および clean ref の exact SHA 受領証が未確認のため、ローカル保全で止める。既存レビュー枝や GitHub への直接 push、PR、merge は行わない。
