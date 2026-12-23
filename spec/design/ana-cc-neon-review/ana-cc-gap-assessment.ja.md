# ANA 運営基盤と Concordia ワークフローの残作業

**最初に通すのは、人の判断を待つ一つのワークを、セッション終了・Cc 再起動の後も同じ判断から一度だけ再開できる経路。** そのうえで実装ワークの完了を Revisor の正規出版と対象 main の再観測に結び付ける。現行 main には判断の入口、起動券、個別の委託管理、Cloud 成果物の搬送、審査の部品がある。この全経路を通した実測は確認できなかった。

|優先|決定済みの到達点|固定 main で確認した現況|不足|
|---|---|---|---|
|P0|Cc が work/run/step の正本、Actio はゴール・前提・完了条件|Cc が task の実行権を確保し、Actio にも run 履歴を記入|条件版の固定、全工程の遷移と再開を Cc に集約|
|P0|判断カードから人が決め、該当工程だけを再開|質問・承認 inbox・管制カード・起動提案・Genius 照会が別々に存在|ワークに残る判断、本人許可の検証、一度だけの消費|
|P0|再接続、取消、失敗、縮退を区別|案件ごとに重複排除・保留・再送あり|共通の受付台帳、停止の確証、古い通知の排除|
|P0|Cloud 実装から正規 main 反映まで一ワーク|Git 受領と審査提出、merged の検出あり|搬送受領証・審査版・正規 squash と remote 実測を連結|
|P0 最小経路 → P1 展開|サービスが宣言し Cc が版固定、AIFormat で追跡|Ex 起動定義、個別 HTTP・WS、Cc 中継案、AIFormat 規約あり|実行契約・認証・トレースを両端で実証|
|P0 記録 → P1 評価|ANA の判断品質と完遂を計測|Cc に個別イベント、Genius に評価と結果の記録あり|共通分母、本人判断の来歴、比較可能な証拠|

**読んだ範囲**　2026-12-23 UTC の調査開始時に GitHub の各 main を再取得し、末尾のコミットに固定。Concordia は終了前にも同一 SHA を確認。本文のリンクは該当ファイルの行を指す。所有者は現行の責務を担うサービスで、未実装分の分担は提案。依存番号は §5 の実装順。未確認は調査した経路での判断で、別ブランチや全製品に対する不存在証明ではない。実装、実サービス起動、再テスト、設定変更、PR、push、外部共有はしていない。言語研究・投機バイナリ実行は対象外。

**設計の読み分け**　[C cc-workflow.md L9–24](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/feature/cc-workflow.md#L9-L24) は起動時の指示注入。[C service-relay.md L274–289](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md#L274-L289) は中継の設計で、取消送信後に cancelled とする記載が残る。今回の基準は本人決定と同梱の [改訂中継案 §6.8–6.11](service-relay.md#L276-L377)、[共通 IF 案 §3–7](concordia-capability-protocol.ja.md#L50-L375)、[同 §8.5](concordia-capability-protocol.ja.md#L492-L554)。後二文書の具体的な型・方式はレビュー中の提案。main への採用や実装の証拠には含めない。

## 1. 実装済みかつ実測証拠あり

合格範囲は記録にある部品まで。Windows の CI と本社での実稼働は分けた。

|ID・所有者|確認できた実測と実装|残り・依存・受入条件|
|---|---|---|
|E1 Genius|[固定版の native CI](https://github.com/LUDIARS/Genius/actions/runs/49500411561/job/152389137610) で release の CTest 成功。[G ci.yml L78–88](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/.github/workflows/ci.yml#L78-L88)、[G CMakeLists.txt L228–239](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/native/tests/CMakeLists.txt#L228-L239) に PostgreSQL 必須のテストを登録。[G pg_card_feedback_test.cpp L61–93](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/native/tests/feedback/pg_card_feedback_test.cpp#L61-L93) と [G pg_outcome_followup_relay_test.cpp L106–160](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/native/tests/outcome/pg_outcome_followup_relay_test.cpp#L106-L160) に評価集計・判断者返信の検証あり|P1-2。Cc の判断 ID と承認対象の版に対応する根拠参照と後日の結果を一対一で追えること。CTest の合格から本番 API の開通は判断できない|
|E2 Lictor|固定版の [Linux](https://github.com/LUDIARS/Lictor/actions/runs/50553546104/job/155987770473)・[Windows](https://github.com/LUDIARS/Lictor/actions/runs/50553546104/job/155987770670) で Test と Hook parity 成功。[L hook-parity.mjs L60–67](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/cpp/tests/hook-parity.mjs#L60-L67) に質問フックの比較あり|P0-2 後に P1-1。実 Cc で質問登録直後の通信断から一つの判断に復帰し、同じ回答を二度適用しないこと。CI は本社や全中継経路を保証しない|

Cc の Git 返送には [C cloud-work-git-return.md L39–49](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/feature/cloud-work-git-return.md#L39-L49) に過去の隔離試験の記録がある。現行 SHA の再合格や Cloud からの実搬送ではないため、現行経路は §2 に置いた。

## 2. 実装あり・統合または実動未検証

|ID・現行所有者|あるものと証拠|残り・依存・具体的な受入条件|
|---|---|---|
|B1 Cc 管制・inbox|[C card-domain.ts L27–52](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/card-domain.ts#L27-L52) は human_action と human_judgment を区別。[C read-model.ts L58–74](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/inbox/read-model.ts#L58-L74) は pending_question_id で問い合わせを区別。[C card-sync.ts L44–63](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/card-sync.ts#L44-L63)、[C service.ts L76–92](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/service.ts#L76-L92)、[C read-model.test.ts L50–80](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/inbox/read-model.test.ts#L50-L80)、[C use-cases.test.ts L38–98](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/use-cases.test.ts#L38-L98)|P0-2。元の問いと一覧は一件、出所が読めない間も保留。人間依頼や旧式の単独カイゼンを「済み」にできても、出所管理の承認は解決できないこと|
|B2 Cc 人の回答・Lictor|[L ask_question_relay.cpp L162–184](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/cpp/src/ask_question_relay.cpp#L162-L184) は HTTP で質問を送り失敗時に未取得を返す。[L pending_question_gate.cpp L14–43](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/cpp/src/pending_question_gate.cpp#L14-L43) は入力待ち。[C question-authorization.ts L32–42](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/discord/question-authorization.ts#L32-L42)、[C answer-question.ts L127–161](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control/answer-question.ts#L127-L161)、[C answer-question.test.ts L42–62](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control/answer-question.test.ts#L42-L62)、[C question-authorization.test.ts L24–45](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/discord/question-authorization.test.ts#L24-L45)|P0-2。質問の回答者検査を維持。投稿 ACK 消失、複数窓からの同時回答、権限取消、回答保存後の再起動を通して有効な回答だけが一度届くこと|
|B3 Cc 起動提案・朝の通知|[C core.ts L3016–3049](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/bootstrap/core.ts#L3016-L3049)、[C launch-proposals.ts L93–103](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/api/launch-proposals.ts#L93-L103)、[C service.ts L250–311](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/service.ts#L250-L311) に承認と本人券の発行・消費。[C service.ts L343–386](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/service.ts#L343-L386) の起動は取引の外。[C service.test.ts L43–50](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/service.test.ts#L43-L50)、[C service.test.ts L133–143](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/service.test.ts#L133-L143)、[C morning-digest-runner.ts L82–95](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/morning-digest-runner.ts#L82-L95)、[C morning-digest.test.ts L190–197](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/launch-proposals/morning-digest.test.ts#L190-L197)|P0-2。二度押し、券消費後の停止、起動応答の消失に対し既存起動を照合。提案の approved・launched・launch_failed とワークの結果を別に表示。通知既読で承認しない|
|B4 Cc お伺い・Genius|[C decision.ts L23–31](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/inquiry/decision.ts#L23-L31) は proceed / ask_human / self_judge。[C genius-client.test.ts L13–42](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/inquiry/genius-client.test.ts#L13-L42)。[C guard.ts L81–109](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control/goal-stop-question/guard.ts#L81-L109) に根拠と回答記録、[C goal-stop-question.test.ts L52–88](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control/goal-stop-question/goal-stop-question.test.ts#L52-L88) に棄権条件。[C core.ts L3854–3874](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/bootstrap/core.ts#L3854-L3874) は個人契約の無人入力を抑止|P0-2。照会と自動回答を区別し、現行の抑止を維持。Genius の根拠あり・なし・障害の全てで本人許可が要る工程は人を待つこと|
|B5 Cc 委託・Actio タスク|[C state-store.ts L58–84](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/state-store.ts#L58-L84) と [C state-store-actio.test.ts L16–46](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/state-store-actio.test.ts#L16-L46) に一タスク一実行の確保。[C actio-task-client.ts L268–290](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/actio-task-client.ts#L268-L290)、[C actio-task-client-runs.test.ts L96–117](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/actio-task-client-runs.test.ts#L96-L117) に履歴の PATCH。[A task_write.cpp L26–34](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/cpp/src/db/task_write.cpp#L26-L34)、[A task_projection.cpp L15–23](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/cpp/src/db/task_projection.cpp#L15-L23)、[A task_write.cpp L60–78](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/cpp/tests/task_write.cpp#L60-L78) でタスク項目を確認|P0-1。現行履歴を保持して移行し、旧 PATCH の遅着や Actio の復旧で Cc の実行権が二重化しないこと|
|B6 Cc 監視・抑止|[C state.ts L20–54](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/cloud-observation/state.ts#L20-L54)、[C state.test.ts L6–37](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/cloud-observation/state.test.ts#L6-L37) は無通信・再送・reported_finished を区別。[C circuit-breaker-service.ts L27–46](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/management/circuit-breaker-service.ts#L27-L46)、[C circuit-breaker.test.ts L22–54](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/management/circuit-breaker.test.ts#L22-L54) に新規起動の制限。[C Control.test.tsx L105–149](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/web/src/pages/Control.test.tsx#L105-L149) に旧表示の鮮度・部分読取|P0-3。再送で生存期限を延ばさず、停止中も照合でき、未確認の終了報告やキャッシュで後続を動かさないこと|
|B7 Nexus runner|実装の参照先は権限のある環境で確認。対向試験は未確認|P1-1。Cc との双方向契約、プロセス再起動後の未 ACK 復旧、貸出取消後の停止結果を両端で照合すること|
|B8 Excubitor 起動管理|[X catalog_schema.cpp L138–155](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/native/src/catalog/catalog_schema.cpp#L138-L155)、[X protocol_request.cpp L10–17](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/native/src/local_control/protocol_request.cpp#L10-L17)、[X catalog_test.cpp L67–86](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/native/tests/catalog_test.cpp#L67-L86)、[X service_control_test.cpp L120–157](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/native/tests/service_control_test.cpp#L120-L157) に起動定義・ローカル操作・プロセス識別の検査|P0-3 → P1-1。停止確認済みの登録対象だけを起動。疎通不能時の二重起動を防ぎ、起動応答と業務完了を分けること|
|B9 Horreum 登録管理|実装の参照先は権限のある環境で確認。Cc 向け原子更新の成立は未確認|P0-1。登録試験に加え、Cc の遷移・重複排除・配信予定が同一トランザクションで確定すること|
|B10 Cc Cloud 搬送・提出|[C git-return.ts L50–87](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/cloud-work/git-return.ts#L50-L87) は隔離受領、祖先・対象確認、空の ref への作成、提出予約と review-receipt。[C git-receiver.integration.test.ts L12–41](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/cloud-work/git-receiver.integration.test.ts#L12-L41)、[C local-pr-submission.test.ts L24–54](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/pr/local-pr-submission.test.ts#L24-L54)。既存の受領票は oid と PR 応答を保存|P0-4。申告した Cloud 版、登録先の clean ref、Rv の受理 SHA の一致を受領側で証明。受付不明なら再提出前に照合|
|B11 Revisor 審査・出版と Cc 読取|[R workspace.mjs L168–190](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/workspace.mjs#L168-L190)、[R workspace.mjs L221–250](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/workspace.mjs#L221-L250)、[R auto-merge.mjs L7–26](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/auto-merge.mjs#L7-L26)、[R local-merge.mjs L462–513](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/local-merge.mjs#L462-L513)、[R local-merge.test.mjs L118–172](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/test/local-merge.test.mjs#L118-L172)。[C goal-machine.ts L107–128](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/goal-machine.ts#L107-L128) は merged で確認キューと completion_detected、[C goal-machine.test.ts L75–107](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/goal-machine.test.ts#L75-L107) で照会不能を区別|P0-4。従来の確認キューは維持。merged イベントは確認開始の手掛かりに限り、出版と対象 main の実測を揃えた一ワークだけを完了にする|
|B12 Cc 人間確認・個別フロー|[C confirmation-policy.ts L15–30](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/confirmation-policy.ts#L15-L30)、[C confirmation-application.ts L13–26](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/confirmation-application.ts#L13-L26)、[C confirmation-application.test.ts L39–49](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/confirmation-application.test.ts#L39-L49) に選択版の照合・予約・読戻し。[C driver.ts L115–136](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/gen5-flow/application/driver.ts#L115-L136)、[C driver.test.ts L56–82](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/gen5-flow/application/driver.test.ts#L56-L82) に個別の観測と重複排除|P0-1 → P0-2。既存のタスク確認、Gen5 の段階、審査開始の観測を、明示的に関連付けた work から参照できること。単独では後続実行の許可にしない|

## 3. 未実装・部分実装の差分

既存部品を残し、表の受入条件を追加する。ID が同じ行は同一工程で実施する。

|工程・担当案|現物との具体的な差|受入条件|
|---|---|---|
|P0-0 Cc・サービス提供者|[C service-relay.md L143–161](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md#L143-L161) は Ex 集約。[X catalog_test.cpp L75–84](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/native/tests/catalog_test.cpp#L75-L84) は未定義キーを落とす。新しい機能宣言の正本は各提供者|承認済みの登録先から Describe を収集。Cc は提供者、機能 ID、版・ダイジェスト、入出力・成果物参照、実行特性、エラー・イベント、権限・人の許可を検証して固定。破壊変更・衝突・未知の必須値を拒否。廃止後の新規選択を止め、旧 run は固定版で照合か保留。Ex は起動・所在に限定|
|P0-0 AIFormat・Cc・提供者|[C service-relay.md L108–114](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md#L108-L114) と [C service-relay.md L543–548](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md#L543-L548) の WS/JSON、[C genius-client.ts L77–92](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/inquiry/genius-client.ts#L77-L92) の既存通信と、新 IF を区別。基準は [F service-transport.md L30–44](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/service-transport.md#L30-L44)、[F service-transport.md L66–74](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/service-transport.md#L66-L74)、[F service-transport.md L209–224](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/service-transport.md#L209-L224)|TCP、TLS 1.3 相互認証、無圧縮バイナリ、固定部と CBOR。要求ごとに serviceAuth・subjectAuth、操作権、必要な人間許可を独立検査。Cr 接続断で対象利用者セッションを双方失効。再接続で復活しない。カタログ追加で権限を増やせない|
|P0-1 Cc・Actio|B5 と [C actio-task-revision.ts L3–5](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/actio-task-revision.ts#L3-L5) の既存版はタイトル・本文・優先度。[C task-workflow-v3.md L16–21](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/feature/task-workflow-v3.md#L16-L21) の分担と、新しい一ワークの境界が異なる|Actio 上のゴール・前提・完了条件の参照と版を固定。Cc に workId / runId / stepInstanceId / attempt、担当世代、定義版、現在状態、遷移理由を永続化。再開は Cc だけから復元。条件変更は差分提示と再判断。旧履歴は照合用に保存し、新 run を Actio に二重記帳しない|
|P0-1 Horreum・Cc|B9。Cc の必要とする保存操作の版と原子性は対向検証が必要|Ho 経由の PostgreSQL で状態の条件付き更新、イベント重複排除、送信予定を一括確定。固定版と実行する文の互換性を検証。保存前に ACK しない。旧担当の書込拒否、途中停止で全件反映か全件不反映、KVS 全損後の復元を検証|
|P0-2 Cc 判断サービス・管制画面|B1–B4。[C card-discard-policy.ts L43–54](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/card-discard-policy.ts#L43-L54)、[C discard.test.ts L89–102](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/discard.test.ts#L89-L102) は終了セッションの判断を破棄。[C launch-proposals-cards.test.ts L16–24](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/launch-proposals-cards.test.ts#L16-L24) は提案が pending を抜けると閉じる|従来のセッション単位の破棄を維持。ワークの判断は Cc の工程を出所とし、セッション交代で消えない。カードは出所の投影。下記の選択・本人確認・一回消費・失効を実証|
|P0-3 Cc・提供者|B6–B8。[C service-relay.md L280–289](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md#L280-L289) の送信だけで cancelled にする設計を改める。貸出失効と業務取消の区別も必要|Execute は受付と完了を分ける。GetStatus / GetResult / Cancel と提供者から Cc への ReportEvent を同じ試行で照合。再接続、通知欠番、順序逆転、停止確認は下表の通り。Describe を含め六操作を両端で試験|
|P0-3 Cc・各呼出先|[F service-transport.md L142–152](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/service-transport.md#L142-L152) に要求起点の実行トレース。B6 の Cloud 観測や [C driver.ts L128–136](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/gen5-flow/application/driver.ts#L128-L136) の提出イベントからは全 req/res が再現できない|一要求一応答。応答時点までに実行した全サービスの req と res または未観測、同時点の全体状態を返す。接続と requestId で対応、再照会は別要求。未実行工程、他要求、秘密、生フレームを除外し権限別に伏せる。待ち切れでも途中経過を返す|
|P0-4 Cc・Revisor|[C runtime.ts L142–176](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/runtime.ts#L142-L176)、[C completion-blackbox.ts L18–29](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/completion-blackbox.ts#L18-L29)、[C completion-blackbox.test.ts L61–67](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/completion-blackbox.test.ts#L61-L67) は対話経路で merged を completed と判定し得る。[C sync-pr-evidence.ts L30–42](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/sync-pr-evidence.ts#L30-L42) は reviewed_head_sha を保存しても reflection は unknown。[C pr-evidence.ts L23–32](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/pr-evidence.ts#L23-L32) に版変更時の失効あり|この判定を新 work の最終判定に直結させない。§5 の受領証、審査、正式出版、観測を一組で検査。旧 DB のシード、遅着した別版の合格、重複イベントでも早期完了しない|
|P1-1 Nexus・Cc|Cc 側の [C protocol.ts L362–381](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/federation/protocol.ts#L362-L381) と [C protocol.test.ts L13–24](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/federation/protocol.test.ts#L13-L24) を基準に、両端の対応関係を再確認する|Cc の該当する受口と版を確定。候補要求 → 貸出 → 更新 → 結果 → ACK を対向試験し、再接続・貸出失効でも同一割当の二重着手や旧結果による上書きを防ぐ|
|P1-2 Genius・Cc|[G main.cpp L12–35](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/native/src/main.cpp#L12-L35) で確認した CLI は移行とヘルプ。[G card_feedback_service.cpp L15–29](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/native/src/feedback/card_feedback_service.cpp#L15-L29)、[G card_outcome_service.cpp L12–21](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/native/src/outcome/card_outcome_service.cpp#L12-L21) に記録処理。[G card-feedback.md L9–12](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/spec/feature/card-feedback.md#L9-L12) は品質と判断結果を区別。[C control-cards.md L121–127](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/feature/control-cards.md#L121-L127) は破棄カードを学習対象外とする|本人が許可した参照だけを紐付け、根拠の版、候補、採否、後日判明した結果を区別。重送でも一回だけ記録。破棄・撤回・非公開対象を送らない。停止しても人が判断を続行できる|

### 特に注意する既存経路

- **終了処理とカード破棄が重なる。** [C runtime.ts L59–73](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/runtime.ts#L59-L73) と [C runtime.test.ts L54–74](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/taskflow/runtime.test.ts#L54-L74) には、委託子セッションをマージ後に終了へ進める経路がある。もし反映確認待ちをこの子セッションだけに持たせると、セッション終了で判断が消える可能性がある。work に判断を紐付け、子の終了後にも再開できることを試す。
- **カードの巡回は設定で止まる。** [C runtime.ts L88–106](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/control-cards/runtime.ts#L88-L106) の巡回停止中も、新しい判断要求は Cc が保存する。[C inbox.ts L53–66](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/api/inbox.ts#L53-L66) の一覧が再取得されれば、未解決分を再構成できること。表示の失敗を判断の取下げにしない。
- **既存の自動判定と完了判定が同じ語を使う。** 対話経路の completed は確認処理を始める合図になり得る。新しい work.completed の発行者は証跡を検証した Cc に限定し、旧イベント経由の抜け道がないか再生試験を行う。

### 判断カードをワークにつなぐ最小仕様

1. **誰が決めるか**　Cc が工程と同じ取引で decisionId、判断版、対象 work/run/step、許可対象の操作・入力の要約値、条件版、決裁可能な主体、期限を固定する。質問への回答、操作の許可、起動券、Rv のマージ資格は別に確認する。
2. **人に何を出すか**　ゴール、止まった理由、選択肢ごとの作用・取消可否、対象と変更点、根拠とその時刻、不明点、推奨と出所、保留時の扱いを一枚に表示。例は「ビルド済み成果物を指定台帳へ登録」について、登録を許可、差戻し、保留、ワークの取消要求を提示。Genius の参考意見と人の許可は表示も別にする。
3. **何を進めるか**　回答時と実行直前に対象版・本人・権限・有効期限・取消意図を検査。許可の消費と一つの送信予定を同時に保存し、再配信は同じキーで照合。変更後の旧ボタン、別人の回答、済み・既読、Genius の proceed、判断の失効では進めない。拒否・保留で失敗や取消を作らない。
4. **復旧の合格例**　人待ち → 元セッション終了 → Cc 再起動 → 同じ判断を再表示 → 本人が二つの画面から同時回答 → 有効な一件だけ確定 → 配信直前に停止 → 再開後は元の対象に一度だけ効果が出る。再表示、競合、却下理由、判断者、消費時刻を追える。

### 障害時に壊してはいけない境界

|反例|期待結果|
|---|---|
|通知の再送・欠番・逆順、旧試行からの成功|提供者、固定版、実行 ID、試行、イベント ID と連番で照合。同一内容は重複適用せず、異内容は隔離。欠番は照会で埋め、終端を巻き戻さない|
|登録の応答消失、単発の NOT_FOUND|観測を unknown にして同一台帳を照会。未実行を推定して別の書込先に回さない。再送は同じキーと内容。新試行は確定失敗・効果なし・許可有効の場合のみ|
|Cancel 受付、応答消失、古い Cancel|意図を保存し cancelling。新規発行、再試行、代替実行を停止。対象試行・cancelId・expectedSeq・期限を照合。未送信取消は発行撤回として記録。受付・拒絶・通信断だけで元処理の終端を作らない|
|取消と成功・失敗が競合|実際に取消で停止したら cancelled。業務エラーで終われば failed。処理が先に成功したら succeeded。実行期限による停止の証拠があれば timed_out。残存効果を別記し、部分反映や矛盾は blocked。必須条件が既に全て成立した run は取消が間に合わず completed|
|読取不能、Ho 障害、Cr 切断|同一提供者の共有台帳を優先。代替読取は固定済みで独立に認可され、資源・世代・型・鮮度・証拠能力が等しいものだけ。古い表示は参考用。永続化不能なら新規発行・未保存 ACK を止める。認証不能時は権限を下げて通さない。無関係な run は継続|

## 4. 要決定・調査不能

|担当・期限|根拠と未確認点|判断できる条件|
|---|---|---|
|AIFormat 管理者・各提供者、P0-0|[F README.md L18–39](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/README.md#L18-L39)、[F common-identifiers.md L24–35](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/common-identifiers.md#L24-L35)、[F common-identifiers.md L50–60](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/common-identifiers.md#L50-L60)。六操作の正式番号、全提供者の採用済みコードと資格の組合せは未確定|定義元と台帳で照合し、契約・操作・エラー番号とサービスコード・認証種別を個別に確定。実験値を正式値として送信しない|
|Actio・Cc・Ho、P0-1|B5・B9。条件版の表現、旧実行中データの引継ぎ、名前付き文の版変更時の扱い|移行対象ごとの現担当・最終確認位置・旧読取停止時点と重複防止条件を合意。不一致は保留にして自動推定しない|
|Cc・人の決裁者、P0-2|B1–B4。判断の種類ごとの決裁主体、代理可否、有効期限、Genius に渡せる範囲|対象別の表を確定。未設定の許可は保留。閲覧権限があっても決裁できない例を通す|
|Cc・Rv・本社運用、P0-4|[R scratch-space.mjs L25–51](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/scratch-space.mjs#L25-L51)、[R scratch-space.test.mjs L10–30](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/test/scratch-space.test.mjs#L10-L30)、[R local-workspace.md L61–78](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/local-workspace.md#L61-L78)。実効先と空き容量は未実測。B10 の経路の正式採用と稼働は未確認|審査前に reviewScratchRoot の実効先、対象ボリュームの空き、必要量と観測時刻だけを確認。不足・読取不能は環境保留。設定・並列数変更は別作業。登録先と受領側を特定して実搬送を検証|
|各サービス運用者、P1-1/2|[G cpp-port-handover.md L12–17](https://github.com/LUDIARS/Genius/blob/5d3f5358521c776764635b189fd45066e3567c87/spec/plan/cpp-port-handover.md#L12-L17)、[X native-migration.md L13–22](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/spec/plan/native-migration.md#L13-L22)、B7。新旧実装の切替、本社 Windows 常駐版、別セッションの作業中内容・未 push 設計、Nexus と Cc の対向契約は未確認|起動対象の版、実行ファイル、デプロイ記録、対向試験の対象 SHA を突合。進行中の担当と重複を調整してから着手。旧 Node 版の合格だけで移植完了にしない|

## 5. 最短の実装順と完了試験

1. **P0-0 契約を絞る。** ビルド状態の読取と成果物参照の登録・読戻し一組に限定。共通操作と拒否例、条件版、必要な人の判断、成功と取消の証拠を固定する。任意コマンド、探索、秘密取得を宣言対象にしない。並行して固定版 CI の失敗原因を切り分ける。
2. **P0-1 Cc の台帳を作る。** Actio の条件を凍結し、複数セッションから一つの work を再開。Ho の束が利用できるまで隔離した契約試験に留め、永続化の実証を本番受入の条件にする。§6 の計測をここから記録。
3. **P0-2 判断カードを一往復させる。** §3 の再起動・二重回答例を実証。画面、inbox、元の工程が一つの決定を示す。Genius 接続はこの段階の前提にしない。
4. **P0-3 一提供者で復旧を通す。** 同期読取、非同期登録、途中切断、結果の再照会、取消競合を注入。重複した効果がなく、トレースと永続履歴から同じ終端を説明できること。
5. **P0-4 実装ワークを最後まで通す。** 下記の証跡を揃え、保護を維持した正規経路で一本を確認。証拠が欠けた場合の停止と再開も試す。
6. **P1-1 横展開、P1-2 評価。** Nexus・Lictor と Ex の再接続と版更新を試験し、二つ目の提供者を Cc のサービス別分岐追加なしで参加させる。Genius の参照と後日評価は独立に導入し、同じ条件の対象群で比較。

### P0-4 の証跡と判定

通常の Cloud 実装は、実装内容確定 → 提出ブランチ確定 → 正規搬送 → Rv ローカル PR → テスト・レビューと修正反復 → 規定条件下の自動マージ・正規 push → 対象 main の再観測まで同じ work とする。既存の編集前の隔離ブランチ規則も維持。[C submission-route.ts L49–76](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/work-submission/submission-route.ts#L49-L76) の経路選択で登録先が合わない場合は保留。今回の **Anatomia の GitHub フロー・feat/cpp-native** だけは合意済みの例外として別集計し、Rv 合格実績に加えない。

|Cc が保存する段階|必須の証跡と条件|
|---|---|
|着手と搬送|work/run/step/attempt、repo、base/head の ref と SHA、成果物ダイジェスト、受領元・時刻、登録先の clean 確認、受領側の transferReceipt。Cloud 成果 SHA ＝登録先 ref の完全 SHA ＝提出時に Rv が受理した SHA。提出直前に再確認。[R README.md L21–23](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/README.md#L21-L23) の通り Rv は Cloud feature branch を fetch しない|
|審査|local PR ID、審査版、審査対象 HEAD、検査計画、必須テスト・レビュー結果、承認者と根拠、ブロッカー、詳細ログ参照。修正時は新しい搬送受領証と審査版を記録。HEAD 変化時は再審査を原則とし、Rv 自身が差分同等を認めた場合だけ両 SHA と根拠を記録。Cc 独自の継承は禁止|
|統合と出版|統合時の base/head、Rv の適格判定、merge commit SHA（通常は正規 squash）、最終検査、出版記録との対応、対象 remote・ref、push 成功時刻。[R remote-publication.md L24–37](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/remote-publication.md#L24-L37)、[R local-merge.mjs L492–514](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/local-merge.mjs#L492-L514) に従う。公開保留、保護違反、必要許可なしでは未完。Cc からの人による操作にも [C project-merge-authorization.ts L34–44](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/src/pr/project-merge-authorization.ts#L34-L44) の権限を維持し、自動処理を重複起動しない|
|反映と完了|push 後に登録 remote の refs/heads/main を新規観測。観測 tip SHA、観測日時、出版 SHA との等値または祖先関係、証拠参照、完了条件版、判定日時・状態を保存。履歴不明なら保留。再開時は同じ PR・版・出版を照合し、不明な push を再発行しない。Rv の詳細ログは参照のみ|

|反証用入力|期待する判定|
|---|---|
|同じ SHA が別 repo、別 remote、別 ref にだけ存在|wrong target で未完了|
|GitHub 未マージ PR の試行 merge SHA、緑の notice-only CI、PR 提出のみ、merged でも出版保留|いずれも正規出版の証拠不足で未完了|
|古い審査版の合格、受領後の ref 移動、読取不能、push より古い観測|該当工程で保留し再照合。旧判断は流用しない|
|正規 squash が対象 main の tip、または後続 commit が積まれ同 tip の祖先|全証拠が一致したときだけ一度 completed。feature HEAD 自体が main の祖先である必要はない|
|push 成功直後に Cc 停止、再開後に遅延した失敗通知|出版と remote を再照合。旧試行を区別し、同じ出版を再実行しない。矛盾を解消できなければ blocked|

## 6. ANA 評価を Cc に残す方法

**記録案**　Cc が状態更新と同じ取引で一意なイベントを追記する。対象は work、run、step、試行、判断、実行、審査版。出所とイベント ID、単調な版、発生時刻と Cc 受領時刻、操作主体の種別、判断根拠の参照、条件・定義・カタログの版、遷移前後、結果と効果、証拠参照、計測定義版を保存する。時計の違う端末の時刻を直接差し引かない。生の会話、資格、機密入力、Rv 詳細ログは複製しない。再送は同じ事実として除外し、訂正は元イベントに紐付ける。

|問い|集計方法と誤読防止|
|---|---|
|実装を最後まで運べたか|観測窓と追跡期限を固定し、開始した通常実装 work のうち正規反映を確認できた割合を算出。未完・観測不能・取消・失敗・期限停止の内訳を併記。修正や後継 run で分母を増やさない。例外を別掲|
|判断が詰まる場所はどこか|同一 decisionId・版で表示可能から有効回答まで、回答から再開までを別集計。未回答の経過時間と件数も表示。人が介入した回数を work 単位で数え、再送通知・Genius 回答・起動券を除く|
|復旧しても安全か|通信断から照合までの時間、未解消件数、重複イベント数と実際の二重効果、古い許可の拒否、取消受付から停止確認までを別集計。失敗率に cancelled や unknown を混ぜない。証拠欠落は不明に残す|
|Genius の参照が役立ったか|候補提示・棄権・採否、検索品質の feedback、本人が確認した outcome を別記録。結果判明分の分母と未判明件数を併記。採用を正解とみなさない。破棄カードを除外|
|運営全体が改善したか|同じ repo・案件種別・リスク・完了条件・追跡窓で導入前後の完遂、所要時間、差戻し、介入を比較。対象数と欠測を表示。旧データに反映証拠がなければ新定義の基準期間から開始し、効果量は保留|

**評価の受入**　同じイベント集合を逆順・重複付きで再集計して同じ結果になること。任意の完了、失敗、取消、未確認の一件から対応する証拠まで辿れること。比較データは未入手のため、短縮率・成功率・費用効果の推定値は置かない。

## 7. 調査した main と CI の読み方

固定コミットへの push 起点の GitHub Actions を参照。実行なしは当該検索結果の範囲。ジョブ失敗から製品機能の故障を推定しない。

|記号・リポジトリ|固定 SHA|確認したジョブ・限界|
|---|---|---|
|C Concordia|[82e293a143497388c091a13be050e479002a5fff](https://github.com/LUDIARS/Concordia/tree/82e293a143497388c091a13be050e479002a5fff)|[CI](https://github.com/LUDIARS/Concordia/actions/runs/51187029457) は Node 22/24 で Lint / typecheck 失敗、Vitest はスキップ。[harness](https://github.com/LUDIARS/Concordia/actions/runs/51187029676) も失敗|
|N Nexus|公開版では省略|権限のある環境で再照合|
|L Lictor|[d5495250bc6371aa55abc185ba4c68669a2636b2](https://github.com/LUDIARS/Lictor/tree/d5495250bc6371aa55abc185ba4c68669a2636b2)|[cpp](https://github.com/LUDIARS/Lictor/actions/runs/50553546104) 成功。E2 の範囲|
|X Excubitor|[efcba3ef3e82c1a0675a7a5e3f5912150686715e](https://github.com/LUDIARS/Excubitor/tree/efcba3ef3e82c1a0675a7a5e3f5912150686715e)|[harness](https://github.com/LUDIARS/Excubitor/actions/runs/50799789600) は Notice 成功。製品試験の代用不可|
|A Actio|[c9634beaa669f0dbeac43f1c0c7d9632c201a414](https://github.com/LUDIARS/Actio/tree/c9634beaa669f0dbeac43f1c0c7d9632c201a414)|[Test](https://github.com/LUDIARS/Actio/actions/runs/50989610065) は checkout で失敗。C++ タスクの合否は不明|
|R Revisor|[5def65e3073743441fda9f944da76d86e9b571bf](https://github.com/LUDIARS/Revisor/tree/5def65e3073743441fda9f944da76d86e9b571bf)|[CI](https://github.com/LUDIARS/Revisor/actions/runs/49552192980) の npm test 失敗。個別原因は未判定|
|H Horreum|公開版では省略|権限のある環境で再照合|
|G Genius|[5d3f5358521c776764635b189fd45066e3567c87](https://github.com/LUDIARS/Genius/tree/5d3f5358521c776764635b189fd45066e3567c87)|[CI](https://github.com/LUDIARS/Genius/actions/runs/49500411561) は native release・ASan/UBSan・TSan の CTest 成功。E1 の範囲|
|F AIFormat|[2aaddb03da7242c9af3e522b4684fc627c9b3878](https://github.com/LUDIARS/AIFormat/tree/2aaddb03da7242c9af3e522b4684fc627c9b3878)|該当 run を取得せず。規範文書を確認|
