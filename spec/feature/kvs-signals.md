---
type: feature
title: "KVS の信号 — 速さと通知だけに KVS (Garnet) を使う"
description: "Concordia が KVS (Excubitor の garnet-app) を使う範囲。イベントバスのプロセスの外への配信、セッションの presence、速さのための排他、Codex の枠のプロセスをまたぐ写し、相談の上限に達した依頼者の印 (F5a) だけに使い、正しさ (待ち行列・記録・lease・予算の予約) は DB に置く。KVS への口は 1 つで、許可リストを通った項目だけを TTL 付きで書く。既定は使わず、落ちても今までの動きに戻る。DB と KVS の資格情報はプロセスごとに要るものだけを配る。"
service: concordia
domain: kvs-signals
tags:
  - kvs
  - garnet
  - event-bus
  - presence
  - credentials
  - privacy
status: draft
related:
  - ../design/db-port.md
  - ../plan/2026-12-05-distributed-execution-design.md
  - ./org-key-budget.md
  - ../data/log-retention.md
---

# KVS の信号 (移行の C-9)

仕様 ID の接頭辞は `SPEC-CC-KVS-`。実装は `src/kvs/`・`src/db/process-credentials.ts`・`src/db/credential-distribution.ts`。
移行の設計 (2026-12-05 の分散実行の設計) の §2.1 の 3・4、§2.3、§4.2、§9 の C-9 の行に当たる。

## 1. 決まり

- KVS は速さと通知だけに使う。正しさに関わるもの (待ち行列・記録・worker の lease・予算の予約・委託の払い出し) は
  DB (SQLite か Postgres) に置く。KVS の中身が消えても、遅くなるか通知が遅れるだけで、結果は変わらない。
- KVS に置くのは内部の ID・件数・状態・決まった語・時刻だけ。人の発言・プロンプト・transcript・本文・パス・人の
  platform ID は置かない。人ごとのキーは、管制ごとの鍵で作った HMAC (16 進 64 文字) にする。pub/sub の中身も同じ。
- キーにはすべて TTL を付ける。ハッシュした ID のキーは最長 25 時間。
- 既定は使わない (`CONCORDIA_KVS` 無し)。使わないプロセスは ioredis を読み込まない。
- KVS が無い・落ちているときは、今までの動きに戻る (下の各節の「KVS が無いとき」)。

## 2. 許可リスト (SPEC-CC-KVS-SCHEMA)

`src/kvs/kvs-schema.ts`。種類に無いキー・項目・形の合わない値・範囲の外の TTL は `KvsSchemaError` で断り、KVS には何も送らない。
キーは接頭辞 (本番は `concordia:`) の後ろに置く。

| 種類 | 型 | キー | TTL | 中身 |
|---|---|---|---|---|
| `sessionPresence` | string | `presence:session:<セッション ID>` | 30 秒〜60 秒 | 最後に見た時刻 (秒) |
| `sessionPresenceDbMark` | string | `presence:db:<セッション ID>` | 10 秒〜120 秒 | `1` (DB へ書いた印) |
| `speedLock` | string | `lock:<名前>` (今は `codex-rate-limits` だけ) | 1 秒〜120 秒 | 取ったプロセスの印 (16 進) |
| `codexRateCache` | hash | `cache:codex-rate` | 1 分〜1 時間 | Codex の枠の数・リセットの時刻・plan の語・取得の時刻 |
| `consultLimitMark` | counter | `consult:limit:<世代>:<理由>:<依頼者の HMAC>` | 1 分〜25 時間 | 断った回数 |
| `consultLimitEpoch` | counter | `consult:limit:epoch` | 1 時間〜26 時間 | 印の世代 |

- セッション ID などの内部の ID は、人の platform ID の形 (5 桁以上の数字だけ、Slack の利用者の ID の形) なら断る。
- pub/sub の通り道は `events` (イベントの中継) だけ。中身は §5 の棚卸しが決める。

## 3. 口 (SPEC-CC-KVS-PORT)

`src/kvs/kvs-port.ts` の `createKvsPort` が KVS へ触る唯一の口。生のコマンドは外へ出さない。

- 接頭辞は本番の `concordia:` か、テストの道具 (`@ludiars/test-db`) の `test:...:` だけを受け付ける。Garnet の ACL は
  キーのパターンを持たない (Excubitor の garnet-app の `concordia` ユーザーは `+@all -@admin -@dangerous`) ので、口で守る。
- キーの書き込みは TTL が要る。TTL を付けない書き込みの操作は口に無い。hash の入れ替えと TTL、数の加算と TTL は 1 つの
  MULTI で送る (TTL の無いキーが残る隙を作らない)。
- 速さのための排他を外すときは、読んでから自分の印のときだけ消す (Lua を使わない)。

## 4. 使うか・接続・失敗 (SPEC-CC-KVS-TARGET・SPEC-CC-KVS-FAILURE)

- `CONCORDIA_KVS=on` で使う。接続 URL は `CONCORDIA_KVS_URL` (Excubitor が Vault から渡す)。`on` で URL が無い、
  `on`・`off` 以外の値は、設定の誤りとして起動を止める。URL は目標 (`KvsTarget`) の外へ出さない。
- 接続 (`src/kvs/kvs-connection.ts`): Garnet は INFO を断るので ready check を切る。コマンドの接続は溜めない (offline queue を
  切り、1 回の再送、2 秒で打ち切る)。購読の接続だけ、つながる前の SUBSCRIBE を溜める。接続し直す間隔は最大 5 秒。
  接続の誤りの中身 (URL を含みうる) は捨て、状態だけを伝える。
- 失敗 (`src/kvs/concordia-kvs.ts`): 口の操作は投げない。失敗したら既定の値を返し、落ちた (`kvs_unavailable`)・戻った
  (`kvs_restored`) の変わり目だけを記録する。許可リストに合わない書き込みはコードの誤りとして `kvs_write_rejected` を
  error で記録する (値は記録しない)。
- 開けなかった (driver が無いなど) ときは、起動を止めずに KVS 無しで動く (`kvs_open_failed` を記録する)。

## 5. イベントの棚卸しと中継 (SPEC-CC-KVS-EVENT-INVENTORY・SPEC-CC-KVS-EVENT-RELAY)

`src/kvs/event-relay-inventory.ts` の `EVENT_INVENTORY` が `src/events.ts` の全種類を「出す」か「出さない」に分ける。
型が `Record<種類, …>` なので、種類を足すとここで決めるまで型の検査が通らない (テストは `CONCORDIA_EVENT_TYPES` とも
突き合わせる)。

- 出すのは、項目がすべて内部の ID・件数・状態・決まった語・時刻の種類だけ。受けた側はその項目だけで元のイベントを作り直す。
- 出す種類でも、許可リストに無い項目 (後から型に足した項目など) があれば出さない (KVS には何も送らない)。
- 受けた側は許可リストに合わないメッセージを捨てる。

中継 (`src/kvs/event-relay.ts`):

- worker (cost・workflow) はバスの emit を KVS の pub/sub (`concordia:events`) へ出す (`EventBus.registerRelay`)。
- 本体は受けて、自分の印でないものを `emitLocal` で自分の購読側 (WS・SSE・Discord の Bot) へ渡す。受けたイベントは中継へ戻さない。
- chat-worker は本体の WS からイベントを受けるので、出しも受けもしない (WS から受けたイベントも `emitLocal` で渡す)。
- KVS が無いとき: 今までどおり、worker のイベントは本体へ届かない。本体は定期の読み直しで別のプロセスの書き込みを拾う。

棚卸し (52 種類、出すのは 25 種類):

| 種類 | 出すか | 出す項目 (`?` は任意) / 出さない理由 | どこで出るか |
|---|---|---|---|
| `consultation.safety_blocked` | 出す | `audit_id`・`ts` | 本体 (相談の情報保護の判定) |
| `org_budget.owner_notice` | 出さない | text (持ち主へ送る文) | 本体 (予算のしきい値) |
| `session.started` | 出さない | repo_path (作業のパス) | 本体 (登録)・chat-worker (取りこぼしの補い) |
| `session.lost` | 出す | `session_id`・`ts` | 本体 (sweeper) |
| `session.ended` | 出す | `session_id`・`ts` | 本体 (終了の流れ) |
| `session.event` | 出す | `session_id`・`kind`・`ts` | 本体 (API・taskflow・統計の見張り) |
| `session.task_changed` | 出さない | previous_task・current_task (作業の文) | 本体 (登録の更新)・実装の道具 |
| `chat.posted` | 出さない | author_label (人の表示名)・mention_user_ids (人の platform ID)・channel (チャンネルの名前) | 本体 (チャット・巡回・配備の記録ほか) |
| `task.enqueued` | 出す | `session_id`・`task_id`・`kind`・`ts` | 本体 |
| `operational.claim.opened` | 出さない | resource・branch・note (作業の文) | 本体 (テストの交通整備) |
| `operational.claim.released` | 出さない | resource・branch・note (作業の文) | 本体 (テストの交通整備) |
| `skill.snapshot` | 出さない | repo_path (作業のパス)・skill_name | 本体 (skill の API) |
| `report.generated` | 出す | `session_id`・`ts` | 本体 (終了の流れ) |
| `rule.changed` | 出す | `rule_id`・`action`・`ts` | 本体 (規則・巡回の API) |
| `delegation.templates_changed` | 出す | `action`・`template_id`・`call_name`・`ts` | 本体 (委託のテンプレートの API) |
| `delegation.mirror` | 出さない | text (委託の発言の写し) | 本体・workflow-worker (委託の見張り) |
| `delegation.run_changed` | 出す | `parent_session_id`・`run_id`・`status`・`ts` | 本体・workflow-worker (委託の run の状態) |
| `taskflow.user_decision` | 出さない | text (判断の文)・mention_user_id (人の platform ID) | 本体 (taskflow) |
| `taskflow.completion_detected` | 出す | `session_id`・`pr_number`・`outcome`・`decision_id`?・`ts` | 本体 (taskflow) |
| `taskflow.residual_checked` | 出す | `session_id`・`outcome`・`pending_count`・`ts` | 本体 (taskflow) |
| `taskflow.continue_requested` | 出さない | text (続ける指示の文) | 本体 (taskflow) |
| `director.plan_submitted` | 出さない | markdown (計画の本文) | 本体 (Director の API) |
| `director.step_changed` | 出す | `case_id`・`step_id`・`status`・`previous_status`・`ts` | 本体 (Director) |
| `team.created` | 出さない | name・slug (チームの名前) | 本体 (チームの API) |
| `team.changed` | 出す | `event_id`・`team_id`・`fields`・`ts` | 本体 (チームの API・Discord のチームの管理) |
| `department.changed` | 出す | `event_id`・`department_id`・`subsidiary_id`・`action`・`fields`・`ts` | 本体 (部署) |
| `consultation.channel_restore_requested` | 出す | `event_id`・`consultation_id`・`subsidiary_id`・`mode`・`ts` | 本体 (相談の API) |
| `consultation.proposed` | 出さない | channel_id (Discord のチャンネルの platform ID) | 本体 (相談の API) |
| `discord.private_channel.requested` | 出す | `event_id`・`private_channel_id`・`ts` | 本体 (報告用チャンネルの API) |
| `discord.test_forum.purge_closed_requested` | 出す | `event_id`・`subsidiary_id`・`ts` | 本体 (Test フォーラムの管理) |
| `staff.access_changed` | 出す | `platform`・`ts` | 本体 (社員名簿・privacy の API) |
| `team.card_requested` | 出さない | title・body (カードの本文) | 本体 (チームのカード・Director の巡回) |
| `inquiry.resolved` | 出さない | supervisor_user_id (人の platform ID)・category | 本体 (問い合わせの API) |
| `process.started` | 出さない | cwd・command (パスとコマンド) | 本体 (プロセスの起動) |
| `process.log` | 出さない | line (出力の本文) | 本体 (プロセスの起動) |
| `process.exited` | 出さない | process_name (コマンドの名前) | 本体 (プロセスの起動) |
| `stat.collected` | 出す | `session_id`・`stat_id`・`ts` | 本体 (統計の API) |
| `pr.changed` | 出す | `reason`・`ts` | 本体 (PR の取り込み・照合) |
| `error.reported` | 出さない | message・detail (誤りの文。 本文や値を含みうる) | 各プロセス (エラーの報告) |
| `session.inject` | 出さない | text (指示の本文)・author_label (人の表示名) | 本体・各 Bot・委託ほか |
| `session.stall_nudged` | 出す | `target_session_id`・`idle_sec`・`ts` | 本体 (停滞の確認) |
| `session.human_todos_changed` | 出さない | text (報告の本文) | 本体 (人のやることの巡回) |
| `transcript.frame` | 出さない | payload (transcript の中身) | 本体・Discord の Bot |
| `session.permission_request` | 出さない | tool_input (道具の入力)・requester_user_id (人の platform ID) | 本体 (権限の確認) |
| `question.posted` | 出さない | question・options (質問の本文)・requester_user_id (人の platform ID) | 本体 (質問の橋渡し) |
| `question.answered` | 出さない | answer_text (回答の本文)・answerer (人の platform ID) | 本体 (回答) |
| `question.resolved` | 出す | `target_session_id`・`question_id`・`ts` | 本体 (質問の失効) |
| `session.message` | 出さない | message (発言の行そのもの) | 本体 (発言の層) |
| `session.message.summary` | 出す | `target_session_id`・`latest_id`・`ts` | 本体 (発言の層) |
| `federation.site.connected` | 出す | `site_id`・`ts` | 本体 (本社の連合の受け口) |
| `federation.site.disconnected` | 出す | `site_id`・`ts` | 本体 (本社の連合の受け口) |
| `ping` | 出さない | プロセスの中の生存確認で、 外へ出す意味が無い | 本体 (WS の生存確認) |

## 6. セッションの presence (SPEC-CC-KVS-PRESENCE)

`src/kvs/session-presence.ts`。Lictor の heartbeat・event・pending-tasks の poll は、そのたびに `sessions.last_seen_at` を書いていた。

- KVS を使うときは、毎回 `presence:session:<id>` に最後に見た時刻を TTL 60 秒で置く。DB へは、セッションごとに 60 秒に 1 回
  だけ書く (`presence:db:<id>` を NX で置けたプロセスだけが書く)。lost の判定 (既定 30 分) に比べて十分短い。
- sweeper は lost にする前に KVS の presence を見て、判定の時刻より後に見ていれば lost にせず DB を書き直す
  (`SessionsRepo.writeLastSeen`。間引かない)。
- KVS が無いとき: 毎回 DB に書く。sweeper は DB だけで判定する。

## 7. 速さのための排他 (SPEC-CC-KVS-SPEED-LOCK)

`src/kvs/speed-lock.ts`。重い処理をプロセスをまたいで 1 本に束ねる印 (`SET lock:<名前> <印> NX PX <ms>`)。正しさには使わない:
KVS が消えても・落ちていても、同じ処理が 2 本走るだけで済むものに限る。取れなければ null、KVS が無ければ「取れた」(自分で処理する)。
正しさに関わる lease (worker の lease・予算の予約・委託の払い出し) は DB に置く (db-port §15.6)。

## 8. キャッシュ (SPEC-CC-KVS-CACHE)

`src/kvs/codex-rate-shared-cache.ts`。Codex の枠 (`codex app-server` の rateLimits) は本体・cost-worker・workflow-worker・
chat-worker がそれぞれ 4 分ごとに `codex app-server` を起こして読んでいた。

- 読んだ値 (数・リセットの時刻・plan の語・取得の時刻だけ) を `cache:codex-rate` に TTL 4 分で置き、ほかのプロセスはそれを使う。
  使うときは取得の時刻で数える (古い値を新しく見せない)。
- 取りに行くのは `lock:codex-rate-limits` (20 秒) を取れたプロセスだけ。ほかのプロセスは写しを短く (最長 15 秒) 待ち、
  来なければ自分で取る。一時的な失敗は写さない。
- KVS が無いとき: 今までどおりプロセスごとに取る (4 分のキャッシュと single-flight)。

HTTP の応答のキャッシュ (`src/shared/redis-cache.ts`、`CONCORDIA_REDIS_URL`) はこの口の外にある (§12)。

## 9. 相談の上限 (SPEC-CC-KVS-RATE-LIMIT、org-key-budget §6.3 の F5a)

`src/kvs/consult-limit-marks.ts`・`src/kvs/kvs-requester-key.ts`。

- 起動前の判定 (`ConsultBudget.admitLaunch`) が人の日・月の上限で断ったら、依頼者の印を置く (`INCR` と `PEXPIRE` を 1 つの MULTI)。
  TTL は日本時間の次の 0 時から 1 時間後まで (最長 25 時間)。次の起動要求は、印があれば DB を読む前に同じ理由で断る
  (止めた記録は依頼者の印を付けずに残す)。
- 印は早く断るのにだけ使う。KVS の値で通す判断はしない (印が無ければ今までどおり DB で判定する)。
- 管理の画面で上限・人の行・停止スイッチ・鍵の状態を変えたら、印の世代 (`consult:limit:epoch`) を上げる。前の世代の印は
  読まれなくなる。世代のキーが消えても世代 0 に戻るだけで、印が読まれなくなる側に倒れる。
- キーの依頼者は HMAC-SHA-256 (`v1\nkvs-requester\n<platform>\n<ID>`)。鍵は管制ごとに 1 つ、組織キー予算の依頼者の鍵とは別
  (KVS の写しから予算の台帳の印を引けないように)。扱いは事業者へ送る仮名の ID の鍵に揃える: env `CONCORDIA_KVS_HMAC_KEY`
  (base64、32 バイト以上。入口で env から外して預かる) があれば使い、無ければ Cc のデータ用フォルダの鍵ファイル
  (`org-budget-keys/kvs-requester.key`。DPAPI と ACL) を読み、無ければ作る。作り直すと前の印が読めなくなるだけ。
  読めなければ印を使わない。
- KVS が無いとき・鍵が無いとき: 印を使わない (毎回 DB で判定する)。

## 10. 資格情報と配り先 (SPEC-CC-KVS-CREDENTIALS)

`src/db/process-credentials.ts` と `src/db/credential-distribution.ts` (正本の表)。db-port §17.2 も参照。

- プロセスの入口 (子を起こす前) で `adoptProcessCredentials(process.env)` を呼び、`CONCORDIA_DATABASE_URL`・
  `CONCORDIA_DATABASE_READONLY_URL`・`CONCORDIA_KVS_URL`・`CONCORDIA_KVS_HMAC_KEY` を env から外して預かる。子のプロセス
  (AI のセッション・道具・git) へは渡らない。値は列挙・JSON・ログに出さない。
- 表に従って、サービスごとに要るものだけを紐付ける。

| code | 入口 | Postgres | KVS | HMAC の鍵 | 中継 | Codex の写し | presence |
|---|---|---|---|---|---|---|---|
| `concordia` | `src/server.ts` | 書く | 使う | 持つ | 受ける | 使う | 使う |
| `concordia-control` | `src/control-worker.ts` | 書く | 使わない | — | — | — | — |
| `concordia-cost` | `src/cost-worker.ts` | 書く | 使う | — | 出す | 使う | — |
| `concordia-workflow` (catalog の外) | `src/workflow-worker.ts` | 書く | 使う | — | 出す | 使う | — |
| `concordia-chat` (catalog の外) | `src/chat-worker.ts` | 書く | 使う | — | しない | 使う | — |
| `concordia-glab-unity-hub` | `src/glab-unity-hub-worker.ts` | 書く | 使わない | — | — | — | — |
| `concordia-knowledge` | `src/knowledge-flow/local-worker.ts` | 書く | 使わない | — | — | — | — |
| `concordia-cloud-artifact` | `src/cloud-work/artifact-ingress-server.ts` | 書く (観測の保管庫のスキーマだけのロール) | 使わない | — | — | — | — |
| `concordia-widget-bridge` | `tools/widget-bridge.mjs` | 使わない | 使わない | — | — | — | — |

- 書くプロセスには `CONCORDIA_DATABASE_URL`、読むだけのプロセスには `CONCORDIA_DATABASE_READONLY_URL` (読み取り専用のロール)
  だけ。今は読むだけのプロセスは無い。写しの検証・毎晩の比較の道具 (移行の C-10・C-11) のように読むだけのプロセスを足すときは、
  表に `database: "read"` の行を足す。
- 表で KVS を使わないプロセスは、`CONCORDIA_KVS=on` が届いても開かない。
- テストが、catalog の Concordia のサービスと別の保管庫を開くプロセスを表が漏れなく含むこと、各入口が資格情報を外して
  自分の code で KVS を開くことを確かめる。

## 11. 入口 (SPEC-CC-KVS-PROCESSES)

`src/kvs/process-kvs.ts` の `startProcessKvs({ code, bus })` が、表の役のとおりに KVS を開いて仕組みをつなぐ。止めるときは
中継を外し、写しを外し、接続を閉じる。

## 12. 残したもの

- HTTP の応答のキャッシュ (`src/shared/redis-cache.ts`) は、共有の `garnet` (`CONCORDIA_REDIS_URL`) に応答の本文を置く。
  この口と許可リストの外にあり、移行の決まり (本文を置かない) に合わない。garnet-app へ移すか外すかは別に決める。
- 本物の KVS でのテスト (`src/kvs/*.kvs.test.ts`、`npm run test:kvs`、TEST_KVS_URL が要る) は Augur に candidate で
  登録している。garnet-test で通るまで candidate。

## 13. テスト

- 偽の KVS (`tests/helpers/fake-kvs.ts`) を口に依存の注入で渡す (vi.mock を使わない)。
- `src/kvs/*.test.ts`・`tests/kvs-session-presence.test.ts`・`src/db/credential-distribution.test.ts`・
  `src/db/process-credentials.test.ts`・`src/db/db-target.test.ts`。
