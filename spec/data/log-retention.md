---
type: data
title: "データ保持: 保管庫ごとの保存期間と削除"
description: "Concordia が人の発言・プロンプト・transcript を保存する場所を列挙し、保管庫ごとに保存期間と退避先を含めた削除を定める。本文を含むものは既定 30 日以内 (届け終えた会話の入力は 3 日)、本文を消したあとに残る platform の ID と消去の記録は 180 日。ログ系テーブルは 7 日で zip へ退避して消し、zip は中身の最古が 30 日を超えないよう 23 日で消す。Discord の発言削除に追随して本文を消し、人単位の書き出し・削除を管理 API で持つ。消した中身はファイル上でもゼロ埋めする。発言者の名簿への自動登録と、公開コードからの技術レベルの推定は廃止し、集めた値は移行で消した。期限を持たせられていない保管庫が残るので status は partial。"
service: concordia
domain: persistence
tags:
  - sqlite
  - retention
  - archive
  - sweeper
  - event-loop
  - privacy
status: partial
related:
  - ./schema.md
  - ../feature/crash-recovery.md
  - ../feature/staff-roster.md
  - ../feature/participants.md
  - ../feature/tech-consultation.md
  - ../plan/2026-12-05-distributed-execution-design.md
  - ../feature/org-key-budget.md
  - ../design/db-port.md
  - ../feature/cloud-observation.md
  - ../feature/cloud-work-aws.md
  - ../feature/cloud-work-colab.md
  - ../feature/glab-unity-hub.md
updated: 2026-12-10
---


# データ保持: 保管庫ごとの保存期間と削除

## 決定

- 保管庫ごとに保存期間を決め、**退避先 (zip・アーカイブ・委託の指示ファイル) も期限で消す**。期間は env で変えられる。
- 既定は **本文を含むものは 30 日以内、本文を消したあとに残る platform の ID と消去の記録は 180 日**。監査は本文を持たず、
  時刻・種別・件数などのメタデータと参照にとどめる。
- 消す処理は sweeper から毎晩 1 回行う (§6.1)。夜に Cc が止まっていて 24 時間を超えたら、次の周期で取り戻す。
- 消した行の中身は DB ファイル上でもゼロ埋めする (`secure_delete`)。掃除のあとに WAL を切り詰める (§6.2)。
- Discord で発言が消されたら、中央に保存したその発言の本文も消す。人単位で書き出す・消す手段を持つ。
- 発言した人を名簿へ自動登録する動きと、公開コードから技術レベルを推定して依頼者メモに持つ機能は廃止し、集めた値は消す (§5)。

根拠: 分散実行設計 [v0.4](../plan/2026-12-05-distributed-execution-design.md) 第 1 部 §4.4・§7、別アカウント方針レビュー
C7 (保存期間と削除が未定)・C9 (Discord / Slack の開発者規約)。

Discord Developer Policy の条文 (目的の限定、利用者の profiling の禁止、利用者が消した内容への追随など) は、この変更では
**原文を確認していない (未確認)**。本書の決定は設計 v0.4 §7 の要求に合わせたもので、規約の条文との突き合わせは別に行う。

### 設計 v0.4 §7 との関係

§7 は「期間が決まるまでは、保存期間の無い保管庫に新しく書き込む機能を OFF にする (案の値で刈る仕組みが入ったものは、
その値で動かしてよい)」とする。本変更は案の値 (本文 30 日・メタデータ 180 日) で刈る仕組みを §2 の保管庫に入れたので、
それらは書き込みを続ける。§6.3 に挙げた「期限を持たせられていない保管庫」は §7 の OFF の対象で、書き込みを止めるかどうかは
保管庫ごとに別タスクで決める (本変更では止めていない。止めると既存機能が動かなくなるため、neco の判断を待つ)。

— ログ系テーブルの 7 日と zip 退避は neco 決定 2026-08-20 / 改定 2026-08-24。保管庫全体の期間は 2026-12-06 (T8)。期間の確定は neco。

## 1. 保管庫の一覧

規模は 2026-12-06 時点の本体 checkout のおおよその値 (中身は開いていない)。

| 保管庫 | 中身 | 本文 | 規模 (概数) | 変更前 | 変更後 (§2) |
| --- | --- | --- | --- | --- | --- |
| `transcript_logs` (DB) | AI セッションの transcript の複製 (人の指示を含む) | あり | 数万行 | 7 日 → zip | 同じ |
| `session_messages` (DB) | セッションの会話 (Discord / Slack からの指示を含む。metadata に `inject_source`) | あり | 数千行 | 7 日 → zip | 同じ + 発言削除・人単位の削除 |
| `rules_log` / `session_stats` (DB) | ルールの実行記録 / セッションの統計 | 一部 | 数千行 | 7 日 → zip | 同じ |
| `log-archive/*.zip` | 上の 4 表から刈った行 (JSONL) | あり | 数千個 / 百数十 MB | **無期限** | 23 日 (中身は最長 30 日) |
| `logs/channel-archives/*.md` | 消す前の Discord チャンネルの全発言 (投稿者名と本文) | あり | 数十個 | **無期限** | 30 日 |
| `session_events` (DB) | セッションの経緯。`kind='inject'` は指示の本文と source | あり | 数千行 | 90 日 | 30 日 + 発言削除・人単位の削除 |
| `cost_one_shot_calls` (DB) | 単発呼び出し (`src/rules/claude-runner.ts` の `recordClaudeOneShot` ほか) の記録とプロンプト全文 | あり | 万行 / 千万文字規模 | **無期限** | 本文 30 日・行 180 日 |
| `chat_messages` (DB) | meta channel・巡回チャンネルの発言。人の行は metadata に `discord_user_id` / `slack_user_id`。AI・Bot の行も人の発言を引用する | あり | 千行規模 | **無期限** | 本文 30 日 (全行)・ID 180 日 |
| `conversation_inputs` (DB) | 論理会話の受付 (保留中の入力を含む) | あり | — | **無期限** | 本文 30 日・届け終えたら 3 日・発言者 180 日 |
| `delegation_runs.rendered_prompt` / `queue_payload_json` (DB) | 委託の初回指示 (人の依頼文を含むことがある) | あり | — | **無期限** | 終わった委託は 30 日 |
| `delegation-prompts/*.md` | 委託の初回指示のファイル (`src/delegation/service.ts`) | あり | — | **無期限** | 30 日 (mtime) |
| `subsidiary_requests` (DB) | 子会社からの依頼と判定 (`instruction` / `guard_raw` / `user_label`) | あり | — | **無期限** | 30 日 |
| `private_consultations.intake_json` (DB) | 個別相談の受付内容 | あり | — | **無期限** | 閉じてから 30 日 |
| `knowledge_search_requests` (DB、初回利用時に作成) | Slack のナレッジ検索の質問・試行用コンテキスト・質問者 | あり | — | **無期限** | 30 日 |
| `chat_message_reactions` (DB) | 発言に誰がリアクションしたか | なし (ID) | — | **無期限** | 30 日で行を消す |
| `discord_message_map` (DB) | Discord の発言 ID と `chat_messages` の対応 | なし (ID) | 数百行 | 無期限 | 30 日で行を消す |
| `federation_outbox` (DB) | 拠点へ送れずに残った連携イベント (発言の本文を含む) | あり | — | 送信時の TTL のみ (送信の無い拠点は残る) | 30 日で行を消す |
| `privacy_erasure_log` (DB、新設) | 消去を実行した記録 (種別・platform・件数だけ) | なし | — | — | 180 日 |
| `slack_message_map` / `session_message_delivery` (DB) | 発言 ID と内部 ID の対応 | なし (ID) | 数百〜数千行 | 無期限 | **期限なし (§6.3)** |
| `team_discussion_messages` (DB) | チーム討議の発言 (`author_id` / `content`) | あり | — | 無期限 | **期限なし (§6.3)**、人単位の削除は対応 |
| `bounty_reports` / `bounty_reporters` (DB) | バグ報告の原文と報告者 | あり | — | 無期限 | **期限なし (§6.3)**、人単位の削除は対応 |
| `hideouts` (DB) | 人だけの個別相談チャンネルの状態 (`requester_id` / `pending_json`) | 一部 | — | 無期限 | **期限なし (§6.3)**、人単位の削除は対応 |
| `chat_knowledge_chunks` (DB) | 巡回チャットの知識。出典は LUDIARS の文書・Revisor の PR・Notion で、チャットの発言は取り込まない | 文書 | — | 取り込み直しで置換 | 対象外 (人の発言を持たない) |
| `staff_members` (DB) | 社員名簿 (管理者が登録した行) | なし (名前) | 数行 (自動登録分は移行 173 で消去) | 無期限 | 人単位の削除 |
| `participants` (DB) | 発言者の表示名レジストリ。書き手を削除 | なし (名前) | 0 行 (移行 173 で消去) | 無期限 | 書き込みなし |
| `requester_profiles` / `consultation_intakes` (DB) | 依頼者メモ (本人がヒアリングで値を入れたとき・管理者が書いたときだけ作る) / 事前ヒアリング | あり (相談の題・目的) | 数行 | 無期限 | 人単位の削除 |
| `github_actors` (DB) | Issue 連携で、対象リポジトリに起票・ラベル付けした GitHub login の観測名簿 (`src/github/dispatch.ts`) | なし (login) | — | 無期限 | 人単位の削除 (platform `github`) |
| 保留中の入力 (プロセスのメモリ、`src/conversation-hold/held-input-store.ts`) | 持ち主以外の発言を、持ち主が採るか捨てるまで持つ ([会話の保留](../feature/conversation-hold.md)) | あり | — | — | 24 時間 (既存、DB・ファイルに書かない)。発言削除への追随は未対応 (期限で消える) |
| 添付の受け取り (`<tmp>/concordia-discord-{image,file}-inbox/`) | Discord の添付ファイル | あり | — | 7 日 (既存) | 同じ |
| `logs/concordia/*.jsonl` (Vestigium) | アプリのログ (本文・ID は出さない方針、CC-DLG-INV-04) | 原則なし | 2 週間分 | Vestigium の保持期間 | 同じ |
| Praeforma の仕様フラグメント (別サービス) | 人がセッションへ送った指示の本文 (`src/work/inject-instruction-fragments.ts`) | あり | — | Praeforma 側 | **Cc から消せない (§6.3)**。ID・表示名は送らない |

目的の明記 (目的外に使わない):

- `github_actors`: Issue 連携で「信頼できる実行者」の候補を管理者に示すためだけに持つ。登録済みリポジトリで確認できた相手だけ記録し、
  未登録リポジトリの第三者は記録しない。

本体の DB とは別の SQLite (クラウド作業の観測・AWS と Colab の実行の台帳・GLab-UnityHub) は §8。

Concordia の外 (この文書の対象外): Lictor の `session-archive` (transcript の複製、`Lictor/src/session-archive.ts`)、
AI 事業者側の transcript、Discord / Slack 本体。

## 2. 保存期間

| 保管庫 | 消し方 | 既定 | env |
| --- | --- | --- | --- |
| `transcript_logs` / `session_messages` / `rules_log` / `session_stats` | zip へ退避して行を消す (§3) | 7 日 | `CONCORDIA_TRANSCRIPT_LOG_RETENTION_DAYS` / `CONCORDIA_RULES_LOG_RETENTION_DAYS` / `CONCORDIA_SESSION_STATS_RETENTION_DAYS` |
| `log-archive/*.zip` | ファイルを消す。zip の時刻 (名前) から「30 日 − ログ行の保持日数」で消し、中身の最古が 30 日を超えないようにする | **30 日 (中身)** = zip は 23 日 | `CONCORDIA_LOG_ARCHIVE_RETENTION_DAYS` |
| `logs/channel-archives/*.md` | ファイルを消す (最後の発言の日から数える) | **30 日** | `CONCORDIA_CHANNEL_ARCHIVE_RETENTION_DAYS` |
| `session_events` | 行を消す | **30 日** (90 日から短縮) | `CONCORDIA_PURGE_AFTER_DAYS` |
| `chat_messages` (全行)・`conversation_inputs`・`delegation_runs` の初回指示・`delegation-prompts/*.md`・`subsidiary_requests`・閉じた `private_consultations` の受付・`knowledge_search_requests` | 本文を空 / NULL にし、行は残す | **30 日** | `CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS` |
| `chat_message_reactions`・`discord_message_map`・`federation_outbox` | 行を消す | **30 日** | 同上 |
| 届け終えた `conversation_inputs` | 本文を NULL にする (配送の時刻から数える) | **3 日** | `CONCORDIA_DELIVERED_INPUT_BODY_RETENTION_DAYS` |
| `chat_messages.metadata` の platform ID (`discord_user_id` / `slack_user_id` / `discord_message_id`)・`conversation_inputs` の発言者 | ID を落とす | **180 日** | `CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS` |
| `sessions.metadata` の相談 API の依頼者の ID (`discord_requester_user_id`・`consult_api.requester`。動いているセッションと、始まって日が浅いものは残す) | ID を落とす (掃除の `consult-api-requester-ids`) | **180 日** | `CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS` |
| `privacy_erasure_log` | 行を消す | **180 日** | 同上 |
| `cost_one_shot_calls.prompt` | 本文を空にし、文字数と消した時刻を `metadata_json` に移す | **30 日** | `CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS` |
| `cost_one_shot_calls` の行 | 行を消す | **180 日** | `CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS` |

- 期間の考え方: 本文は「障害の調査と、本人・管理者が直近のやり取りを見返す」のに要る範囲として 30 日。届け終えた会話の入力は
  再送に使わないので 3 日。費用と実行の監査 (いつ・どのサービスが・いくら使ったか) は本文が無くても成り立つので、本文を消した行を
  半期 (180 日) 持ち、その時点で platform の ID も落とす。
- env は正の整数 (日)。不正な値 (NaN・0・負・小数) は起動で止める (黙って既定に戻さない)。`CONCORDIA_PURGE_AFTER_DAYS` も同じ。
  監査の日数はプロンプトの日数より、メタデータの日数は本文の日数より短くできない。
- ログ行の保持日数を 30 日以上にすると、zip は作った周期のうちに消える (中身の上限を優先する)。
- 単発呼び出しの一覧 (`GET /v1/cost/...`) は本文を返さない (従来どおり)。本文を消した行は `metadata_json.prompt_chars` を文字数として返す。
- 名簿・依頼者メモ・事前ヒアリング・個人の予算は期限では消さない (本人が使う機能の設定値のため)。人単位の削除 (§4.2) で消す。
- `session_events` を 30 日で消すので、30 日を超えて人の指示が無いセッションでは「直近で指示した人」(`src/control/requester.ts`) が
  引けなくなる。そのときは質問のメンションを付けない (従来の「該当なし」と同じ扱い)。人単位の削除で source を落とした行も同じ。
- **複製・バックアップ**: DB ファイル・zip・アーカイブの複製やバックアップを取る場合は、元の保存期間より長く持たない
  (Cc 自身はバックアップを取らない。移行の一時退避 `src/drop-obsolete-excubitor.ts` は作業後に消す)。
  - Postgres へ切り替えた後: バックアップの世代の日数 (既定 3 日) だけ保存期間が延びる (消した行も、消す前に取った世代が消えるまで残る)。
    `not_covered` の「Postgres のバックアップ (Postgres へ切り替えた後)」(`max_days` = 3)。

## 3. ログ系テーブルの退避 (7 日)

### 背景

`concordia.db` は 2026-08-09 に 1.2 GB 前後、2026-08-20 に 1.5 GB 前後。刈り込み自体は
sweeper に実装済みだったが、保持期間の既定が `CONCORDIA_PURGE_AFTER_DAYS` (当時 90 日) を
共有しており、今の生成速度に追いついていなかった。2026-08-20 時点で `freelist_count` は
ほぼ 0 — purge がほとんど空きページを生んでいない、つまり事実上刈れていない状態だった。

Cc は `better-sqlite3` の同期 API を使うため、テーブル規模がそのままイベントループの
停止時間に効く。母数を減らさない限り、非同期化を入れても再発する。

### 対象

| テーブル | 時刻列 | 保持期間 | 環境変数 |
| --- | --- | --- | --- |
| `transcript_logs` | `ts` | 7 日 | `CONCORDIA_TRANSCRIPT_LOG_RETENTION_DAYS` |
| `session_messages` | `COALESCE(edited_ts, ts)` | 7 日 | 同上 |
| `rules_log` | `ts` | 7 日 | `CONCORDIA_RULES_LOG_RETENTION_DAYS` |
| `session_stats` | `ts` | 7 日 | `CONCORDIA_SESSION_STATS_RETENTION_DAYS` |

`liveness_history` / `service_instance_logs` は Excubitor へ移管済みの旧テーブルで、
保持期間ではなく **テーブルごと落とす**対象 (`src/db/obsolete-excubitor-cleanup.ts`)。
サービス停止を伴うので別手順。

### アーカイブ

- 出力先は `CONCORDIA_LOG_ARCHIVE_DIR`、既定は `dirname(CONCORDIA_DB_PATH)/log-archive`。
- ファイル名は `<table>-<YYYYMMDD-HHmmss-SSS>.zip` (ローカル時刻)。追記はせず、走査ごとに 1 ファイル。
  同一秒内に複数回退避しても衝突しないよう、ミリ秒まで含める。§2 の zip の期限はこの名前の時刻から数える。
- 中身は `<table>.jsonl` 1 エントリ。1 行 1 レコードの JSON で、DB 内部の `rowid` は
  含めない (復元にも解析にも使わないため)。
- zip の書き出しは `src/shared/zip-writer.ts` の自前実装 (deflate)。`file:` 依存を持つ
  このワークスペースで worktree ごとのインストール差を増やさないため、依存を足さない。
- zip は追記も部分削除もしないので、発言の削除 (§4) は zip に及ばない。zip の期限で消える。

### 手順の順序

**読む → zip をディスクへ確定 → 消す**。逆にすると、退避の途中で落ちたときに行だけ
消えて中身が残らない。zip の書き出しに失敗した周期は 1 行も消さず、次の周期へ回す
(退避できないまま消すより、溜める方が戻せる)。

削除は退避した `rowid` の範囲に対して行うが、条件には保持期間の判定式を必ず再掲する。
読みと消しの間でイベントループへ制御を返すため、その隙に同じ rowid 帯へ入った新しい行を
巻き込まないようにするため (`transcript_logs` は `insert()` が `setImmediate` で遅延
flush するので、実際に起こりうる)。退避前に、そうしたバッファは flush しておく。

### イベントループを止めない分割

- 読み取り・削除とも既定 2,000 行のチャンクに割り、チャンク間で `setImmediate` により
  制御を返す。1 走査あたりの上限は既定 50,000 行。上限に当たった場合は `truncated` を立てて
  ログに残し、残りは次の周期で刈る。
- §2 の期限の削除も同じ考え方で、既定 500 行のチャンク・手順ごとに 1 周期 20,000 行の上限。ファイルの削除は
  100 個ごとに制御を返す。

### 夜間実行

zip の同期 deflate と SQLite の同期 DELETE は、チャンク分割後も大きなテーブルでは
イベントループを停止させる。このためログの退避と削除は、sweeper の走査時刻が
**JST 01:00–02:59** に入る場合だけ行う。時刻判定はサーバのローカルタイムゾーンに依存させず、
`src/db/nightly-vacuum.ts` の cron と同じ `Asia/Tokyo` を基準とする。§2 の期限の削除の時刻は §6.1。

## 4. 発言の削除への追随と、人単位の書き出し・削除

### 4.1 Discord の発言削除 (`MessageDelete` / `MessageDeleteBulk`)

- `src/discord/message-delete-follow.ts` が両イベントを受け、`PersonalDataRepo.redactDiscordMessages` で消す。
  受け付けの経路 (`src/discord/ingress.ts`) とは別のファイルに置く。
- intent の追加は要らない。削除イベントは既存の `GuildMessages` intent の範囲で、`Partials.Message` があるので
  キャッシュに無い発言でも届く (`src/discord/gateway-pool.ts`)。
- 消す先 (本文だけを消し、行は残す。何度届いても結果は同じ):
  - `chat_messages` — `metadata.discord_message_id` が一致する行の本文
  - `session_messages` — `metadata.inject_source` が消された発言を指す行の本文・埋め込み・添付 (添付だけの発言も含む)
  - `session_events` — `kind='inject'` で source が同じ発言を指す行の `payload.text`
  - `conversation_inputs` — Discord の会話で `platform_message_id` が一致する行の本文
  - `discord_message_map` — 対応の行を消す
- source の形式は 2 つ。本社の受付は `discord:<uid>:<チャンネル>:<発言>` (チャンネルまで一致させる)、拠点から転送された発言は
  `discord:<uid>:<発言>` (`src/federation/remote-session-site.ts`。snowflake は全体で一意なので発言 ID だけで照合)。
  走査は source の末尾 (`:<発言 ID>"`) で SQL 側を先に絞る。
- 保存していた発言を消したときだけ、`privacy_erasure_log` に件数を残す (§4.3)。
- 及ばないもの: `transcript_logs` (AI の transcript の中の本文は発言 ID で引けない。7 日で消える)、
  `log-archive/*.zip` (期限で消える)、AI 事業者側・Lictor 側の transcript、添付の受け取り (7 日で消える)。
  チャンネル全文アーカイブはチャンネルを消す直前に作るので、作ったあとに削除イベントは来ない。
- **編集の旧い版と、Bot が止まっている間の削除**: `MessageUpdate` で書き換える前の本文は、上書きされた時点で DB の行からは消えるが、
  zip・WAL には期限まで残りうる。Bot が止まっている間に消された発言の削除イベントは後から届かない。どちらも §2 の期限で消える。
- **DM**: Bot への DM は受け付けの経路で扱わず保存しないので、追随の対象も無い。
- Slack の `message_deleted` は未対応 (§6.3)。Slack の source は `slack:<uid>:<ts>` でチャンネルを含まない (Discord と形が違う)。
  人単位の削除は `slack:<uid>` の前方一致で引くので、形の違いは影響しない。

### 4.2 人単位の書き出し・削除 (`/v1/privacy`)

- `GET /v1/privacy/people/:platform/:userId` — その人の発言と、その人についての行を保管庫ごとに JSON で返す
  (`stores.<保管庫>`)。platform は `discord` / `slack` / `github` / `cernere` (`cernere` は §8.6 の
  クラウド実行の台帳だけ)。本体の DB とは別の保管庫の分は §8.6。
- `DELETE /v1/privacy/people/:platform/:userId` (`{ "confirm": "<同じ user ID>" }`) — 1 トランザクションで:

| 保管庫 | 削除での扱い |
| --- | --- |
| `chat_messages` | 本文・発言者名を空にし、metadata から `discord_user_id` / `slack_user_id` / `discord_message_id` を落とす |
| `session_messages` | 本文・埋め込み・添付・発言者名を空にし、metadata から `inject_source` を落とす |
| `session_events` | `payload.text` を空にし、`payload.source` を `redacted` にする |
| `conversation_inputs` | 本文・発言者名を NULL、`author_id` を `redacted`、`platform_message_id` を `redacted:<行 ID>` にする |
| `subsidiary_requests` | 依頼文・判定の生出力・表示名を空、`platform_user_id` を `redacted` にする |
| `staff_members` / `participants` / `requester_profiles` / `consultation_intakes` | 行を消す |
| `bounty_reporters` | 行を消す。その人の報告は原文 (`what_happened` / `repro_steps` / `intake_ref_json`) を空にし、報告者・受取人の参照を外す (修正の記録は残す) |
| `chat_message_reactions` (Discord) | その人のリアクションの行を消す |
| `team_discussion_messages` (Discord) | 本文を空、`author_id` を `redacted` にする |
| `private_consultations` (Discord) | 受付内容を `{}`、`requester_user_id` を `redacted` にする |
| `hideouts` (Discord) | `requester_id` を `redacted`、`pending_json` を NULL にする |
| `knowledge_search_requests` (Slack) | 質問・試行用コンテキスト・質問者を消す |
| `github_actors` (platform `github`) | 行を消す |

- 何度呼んでも同じ結果になる (2 回目は対象が見つからず 0 件)。期限で先に消えていた行の「消した印」の時刻は書き換えない。
- 応答: `{ ok, counts, not_covered }`。`not_covered` は削除が届かない保管庫と、そこから消えるまでの最長日数
  (`src/retention/not-covered.ts`)。AI の応答・転記 (ログ行の保持日数)、zip、チャンネルアーカイブ、委託の指示、単発呼び出しの
  プロンプト、WAL (1 日)、拠点の Cc・Praeforma・Discord / Slack 本体 (Cc から消せない = `null`)。
- 行為者の確認: 名簿・設定の更新と同じ管理トークン (ヘッダー `x-concordia-admin-token`、Cc の env `CONCORDIA_ADMIN_TOKEN`) を
  GET・DELETE の両方に要求する (`src/api/admin-actor-guard.ts`)。書き出しは個人データそのものなので、読み出しも更新と同じ確認にする。
  ヘッダーが無ければ 401、一致しなければ 403、Cc 側が未設定なら 403 (誰も使えない、fail-closed)。
  本人から求めを受けた管理者が本人確認をして実行する。Discord 上の誰でも呼べる入口は作らない。ログには件数と platform だけを出す。
- **書き出しを本人へ渡す前の確認**: 書き出しには管理者の書いたメモ (名簿の `note`、依頼者メモの `notes` / `activities`) や、
  他人の名前を含む本文が入りうる。本人へ渡す前に管理者が中身を確かめ、他人の情報と内部の評価に当たる記述を伏せる。
- 名簿の行が消えたら `staff.access_changed` を出す (役職の判定が変わるため)。

### 4.3 消去の記録 (`privacy_erasure_log`)

発言削除への追随と人単位の削除を実行するたびに、種別 (`message_delete` / `person_erase`)・platform・保管庫ごとの件数を
1 行残す。本文と platform のユーザー ID・発言 ID は持たない。180 日で消す。

## 5. profiling に当たる機能の停止と、集めた値の削除

- **公開コードから技術レベルを推定して依頼者メモに持つ機能** (`6596230`) を削除した
  ([技術相談](../feature/tech-consultation.md) §3.2)。技術レベルは本人が書いた値 → 依頼者メモの既定値 → 聞く、に戻した。
  移行 171 の列 (`github_url` ほか) は凍結済みの移行なので残し、コードは読み書きしない。
  既存データ: **移行 173 (`profile-data-purge`) で値を空 (`''`、時刻は NULL) にする**。
- **発言した人を名簿へ自動登録する動き** (`staff_members` の `touch`、inject 時の `participants` への upsert) を削除した
  ([社員名簿](../feature/staff-roster.md) §2)。未登録の人はヒラ社員と同じ扱いなので、会話とリアクション指示の可否は変わらない。
  `participants` の書き手 (`src/db/participants-repo.ts`) も削除した。
  既存データ: **移行 173 で `staff_members` のうち `role='staff'` かつ `note` が空の行 (自動登録とみなす) と、`participants` の全行を消す**。
  管理職・役員の行と、メモ付きで管理者が残した行は残る。役職なし・メモなしで管理者が手で登録した行も消えるので、必要なら登録し直す。
- **起動しただけで依頼者メモの行を作る動き** (`requester_profiles.ensure`) を削除した。メモの行は、本人が事前ヒアリングで値を入れたとき
  と管理者が Web UI で書いたときだけできる。
- **委託の AI にチャンネルアーカイブを読ませる指示** (チームの観測収集の手順) を削除した。

移行 173 は初回起動で 1 回だけ当たる。§2 の期限の削除も、入れた直後の夜に溜まっていた期限切れの本文をまとめて消す
(手順ごとに 1 周期 20,000 行まで。残りは次の夜)。

## 6. 実装と、まだ及んでいない所

### 6.1 いつ消すか

- sweeper は毎周期 `runRetentionSweep({ inNightWindow })` を呼ぶ。走らせるかは `src/retention/sweep-schedule.ts` が決める:
  夜間窓 (JST 01:00–02:59) の中では、その夜にまだ成功していなければ走らせる (1 晩 1 回)。窓の外でも、最後の成功から
  24 時間を超えていたら走らせる。一度も成功していなければ走らせる。失敗した直後の 1 時間は再試行しない。
- 最後の成功時刻は `schema_meta` の `retention.last_success_at` (ms) に持つ (再起動をまたいで判定するため)。

### 6.2 物理的な削除

- `openDb` が接続ごとに `PRAGMA secure_delete = ON` を設定する (`src/db/index.ts`)。DELETE / UPDATE で不要になった中身を
  ファイル上でゼロ埋めする。移行より前に設定するので、移行 173 の削除にも効く。
- 掃除のあとに `PRAGMA wal_checkpoint(TRUNCATE)` で WAL を切り詰める (旧いページの写しが WAL に残らないように)。読み手に阻まれて
  切り詰めきれなくても失敗にはせず、次の夜にまた試す。
- 複製・バックアップの扱いは §2。

### 6.3 期限を持たせられていない所 (unsupported)

設計 v0.4 §7 の「保存期間の無い保管庫への書き込みは OFF」の対象。書き込みを止めるかは保管庫ごとに別タスクで決める。

| 保管庫 | 理由 | 人単位の削除 |
| --- | --- | --- |
| `team_discussion_messages` (ほか `team_discussion_*`) | 時刻の列が無く、期限を数えられない (列の追加は別タスク) | 対応 |
| `bounty_reports` の原文 | 修正の確認に原文を使う。報告の完了と結び付けた期限は別タスク | 対応 |
| `hideouts` の `viewers_json` | 閲覧者の ID の一覧。チャンネルの開閉に使う | `requester_id` / `pending_json` のみ |
| `slack_message_map` / `session_message_delivery` | 配達の追跡。期限の決め方は別タスク | なし (ID のみ) |
| `knowledge_flow_*` / `daily_goal_*` ほかの業務の受付の表 | 発言 ID を持たず、本文の有無の棚卸しが済んでいない | なし |
| Praeforma の仕様フラグメント | 別サービス。本文だけを送り、発言者の ID・表示名・発言 ID は送らない (参照は source のハッシュ) | Cc から消せない |
| 拠点 (federation) 側の Cc | 拠点の DB。拠点の管理者に同じ削除を依頼する | Cc から消せない |
| Lictor の `session-archive` | Lictor の保管庫 | 対象外 |

ほかにまだ及んでいない所:

- Slack の `message_deleted` への追随。
- 添付の受け取りディレクトリを発言の削除で消すこと (今は 7 日の期限だけ)。
- WebUI に人単位の書き出し・削除の画面 (今は API だけ)。
- `transcript_logs` の本文を発言の削除で消すこと (発言 ID を持たない)。

### 6.4 ファイル

- `src/retention/policy.ts` — 保存期間の既定と env の解決 (純関数)
- `src/retention/expired-files.ts` / `src/retention/file-pruner.ts` — 退避ファイルの選択 (純関数) と削除
- `src/retention/retention-sweep.ts` / `src/retention/sweep-schedule.ts` / `src/retention/retention-runtime.ts` — 1 周期の手順、
  走らせるかの判定 (純関数)、その組み立て
- `src/retention/not-covered.ts` — 削除が届かない保管庫の一覧 (純関数)
- `src/db/personal-data-repo.ts` / `src/db/personal-data-sql.ts` — 発言単位・人単位の消去と書き出しの SQL、共有の SQL 片
- `src/db/retention-expiry-repo.ts` / `src/db/retention-state-repo.ts` — 期限の消去の SQL、最後の成功時刻
- `src/db/cost-one-shot-calls-repo.ts` — 単発呼び出しのプロンプト本文の消去と行の削除
- `src/db/profile-data-purge-migration.ts` — 移行 173 (自動登録・推定の値の削除、`privacy_erasure_log`)
- `src/db/index.ts` — `secure_delete`
- `src/discord/message-delete-follow.ts` — Discord の発言削除の受け口
- `src/api/privacy.ts` — 人単位の書き出し・削除の API
- `src/db/log-archive.ts` / `src/shared/zip-writer.ts` — ログ系テーブルの退避と削除
- `src/sweeper.ts` — 対象テーブルの一覧と周期実行
- `src/bootstrap/core.ts` — 保持期間と退避先の解決、配線

## 7. 組織キー予算 (F18 B9、2026-12-09)

[組織キー予算](../feature/org-key-budget.md) の表の保存期間と人単位の削除。期間と削除の詳細は組織キー予算の §10.3・§10.4 が正本。

- 保管庫: `org_budget_people`・`org_budget_person_links`・`org_budget_limits` (人の上書き)・`org_budget_usage`・
  `org_budget_reservations`・`org_budget_ledger`・`org_budget_refusals`・`org_budget_notices`・`org_budget_admin_log`、
  止めた依頼者の印 `consult_requester_block_marks` (移行 176)。
  どれも本文を持たず、依頼者は管制ごとの鍵の HMAC だけで持つ (生の platform ID を持たない)。
- 目的: 予算の表は組織キーの使用の上限の判定と費用の監査のためだけに持つ。人物の評価・比較・人事の判断には使わない。

### 7.1 保存期間 (掃除の手順は `src/retention/org-budget-retention-steps.ts`)

| 保管庫 | 消し方 | 期間 | 手順 |
| --- | --- | --- | --- |
| `org_budget_ledger` | 行を消す (時刻から) | 180 日 | `org-budget-ledger` |
| `org_budget_refusals` | 行を消す (最後に止めた時刻から) | 180 日 | `org-budget-refusals` |
| `org_budget_notices` | 行を消す | 180 日 | `org-budget-notices` (B6) |
| `org_budget_usage` の日 (全部の段) | 行を消す (日の鍵で比べ、期限を含む日は残す) | 35 日 | `org-budget-day-usage` |
| `org_budget_usage` の人の段の月 | 行を消す (月の鍵で比べ、期限を含む月は残す) | 180 日 | `org-budget-person-month-usage` |
| `org_budget_usage` の会社・組織・Cc 自身の段の月 | 同上 | 13 か月 (396 日) | `org-budget-tier-month-usage` |
| `org_budget_usage` の人のセッション | 行を消す (最後に動いた時刻から) | 180 日 | `org-budget-session-usage` |
| `org_budget_people`・`_person_links`・人の上書き・人の段の集計 | 依頼者の行ごと消す (最後の使用から) | 180 日 | `org-budget-people` |
| `org_budget_admin_log` | 行を消す / 対象の人の印を `redacted` | 1 年 / 180 日 | `org-budget-admin-log` / `-targets` (B6) |
| `org_budget_reservations` | 予約の期限 (数十分) で台帳へ移す | — | 予算の見回り (B4) |
| `consult_requester_block_marks` の規約違反の印 | 行を消す (止めた日から) | 365 日 (`CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS`) | `consult-policy-violation-blocks` |

- 期間は spec で決めた値で、env では変えない。規約違反の印の期間だけは持ち主が env で変えられる (持ち主の判断 D12。正の整数、不正なら起動で止める)。
- 個人の予算と違い、依頼者の行も期限で消す (§2 の「個人の予算は期限では消さない」は、組織キー予算には当てはめない)。
- `sessions.metadata` の相談 API の依頼者の ID (`discord_requester_user_id`・`consult_api.requester`) を 180 日で落とす手順は B4 で入れた
  (`consult-api-requester-ids`、`CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS`。§2 の表)。

### 7.2 人単位の削除 (`/v1/privacy`) に足したもの

予算の表と止めた印は HMAC でしか依頼者を持たないので、本人の ID から **持っている全部の鍵の版** で HMAC を作って引く
(`src/db/org-budget-personal-data-repo.ts`・`src/db/consult-requester-blocks-repo.ts`)。鍵が読み込まれていない起動では
これらの表に届かないので、書き出し・削除の応答の `incomplete` に保管庫を挙げる。

| 保管庫 | 書き出し | 削除 |
| --- | --- | --- |
| `org_budget_person_links` | platform・鍵の版・時刻 (HMAC は出さない) | 行を消す |
| `org_budget_people` | 会社・表示名・確認済み・時刻 | ほかのひも付けが無ければ消す。残るなら表示名を消す |
| `org_budget_limits` の人の上書き | 値 | 依頼者の行を消したときに消す |
| `org_budget_usage` の人の段 | 期間ごとの額 | 依頼者の行を消したときに消す |
| `org_budget_reservations` / `org_budget_ledger` | 時刻・費用・モデル | 依頼者の印を `redacted`、人の段を外す (`redacted`。会社・組織の額は残す) |
| `org_budget_refusals` | 理由・段階・件数・時刻 | 依頼者の印を `redacted:<行 ID>`、人の段を `redacted` |
| `org_budget_admin_log` | その人を対象にした操作の種類と時刻 | 対象の印を `redacted` (まとめ・分けの行はその人の分だけ) |
| `sessions.metadata` | セッション・時刻・項目名 | `discord_requester_user_id`・`consult_api.requester` を落とす (`personal_budget_requester` は移行 180 で全部の行から外した) |
| `consult_intake_vouchers` | 控えの時刻 | 行を消す |
| `consult_requester_blocks` (HMAC の印と、移行 174 の生の ID の表) | 理由の種類と時刻 | 規約違反の印だけを、HMAC と理由の種類を残して理由の文を消す。ほかは消す |

- 依頼者の行が別の platform のひも付けで残る (持ち主が同じ人とまとめた) ときは、その行の予算の判定を保つため、上書き・集計・
  台帳の人の段は残す (消すのはその ID のひも付け・表示名・HMAC の印)。
- 人の段を外した (`redacted`) 予約・台帳の行は、精算・夜の照合で会社・組織の升目だけを数える (`usageCells`)。
- 応答: `{ ok, counts, retained, incomplete, not_covered }`。`retained` は残したもの (`store`・`kept`)・理由の種類 (`reason_kind`)・
  消える日 (`expires_at` = 止めた日 + 規約違反の印の期間)。
- `sessions.metadata` に依頼者の生の ID を持つ項目は上の 2 つ (B9 で洗い出した 3 つのうち、委託の子へ引き継いだ依頼者 `personal_budget_requester` は B10 で書かなくなり、移行 180 で外した。`subsidiary_requests` ほかの表の ID は §4.2)。
- `not_covered` に足したもの: 組織キー予算の台帳 (依頼者の印を外した行が 180 日残る)、廃止した鍵の版の行 (期限まで)、
  SQLite の空き領域 (`secure_delete` でゼロ埋め = 0 日)、複製とバックアップ (Cc は取らない。取る側が消す)、AI 事業者の側の記録、
  事業者へ送った仮名の ID、事業者の管理画面の使用量の記録 (いずれも Cc から消せない)。
- `not_covered` に足したもの (Postgres への移行 C-4):
  - 「Postgres のバックアップ (Postgres へ切り替えた後)」(`max_days` = 3): バックアップの世代の日数 (既定 3 日) だけ保存期間が延びる。
  - 「Revisor の状態 DB (PR の記録・審査レポート・Anatomia の解析・審査キュー・push handoff) とワーカーのログ」(`max_days` = 365): Revisor には人ごとの削除が無い。PR の作成者・セッション ID と、会話を引用しうる PR 本文・出典のリンクは、PR の起点 (マージ・クローズ、無ければ最後の更新) から 180 日で落ちる。審査レポート本文と解析は 90 日、終わった審査の job と push handoff の中身は 30 日、ワーカーのログは 14 日、PR の記録 (状態と判定の要約) は 1 年で消える。消した後もファイルの空き領域に残りうる。
- `not_covered` に足したもの (Postgres への移行 C-9):
  - 「KVS (garnet-app。 KVS を使うときだけ)」(`max_days` = 2): KVS: 本文と生の ID なし。ハッシュした ID のキーが最長 25 時間 (相談の上限に達した印。キーの依頼者は管制ごとの KVS の鍵の HMAC)。人ごとの削除は KVS を探さない。garnet-app はディスクに書かず、止めれば中身が消える ([KVS の信号](../feature/kvs-signals.md))。

### 7.3 止めた依頼者の印の HMAC への移行

- 移行 176 で `consult_requester_block_marks` (platform・HMAC・鍵の版・理由の種類・理由・止めた時刻・削除の時刻) を作る。
- 生の ID で持っていた移行 174 の `consult_requester_blocks` の行は、鍵がある起動のときに HMAC の印 (理由の種類は `other`) へ移して消す
  (移行の中では鍵を読めないため)。鍵が無い間は旧い表もそのまま照合する。
- 照合は照合に使える全部の版で行い、古い版で当たったら書き込みの版へ書き直す。照合できない版の印が残っていれば、その platform の
  依頼者を止める (fail-closed)。持ち主は `DELETE /v1/admin/consult-blocks/marks/:id` で印を確かめて消す。
- 止める口 (`POST /v1/admin/consult-blocks`) に `reason_kind` (`policy_violation` / `other`) を足した。鍵が無ければ 503。
- env `CONCORDIA_CONSULT_BLOCKED_REQUESTERS` は B4 で廃止した (読まない。設定されていれば起動時に警告だけ出す)。
- 旧の個人 AI 予算 (`personal_budget_*`) と月次予算 (`usage_budgets` ほか) は B10 の移行 180 で書き出さずに消した (持ち主の判断 D11)。

## 8. 本体の DB とは別の保管庫 (移行の C-6、2026-12-10)

本体の `concordia.db` とは別の SQLite ファイルが 4 つある。どれも期限での削除と人単位の削除が無かったので、
本体と同じ夜の掃除 (§6.1) と `/v1/privacy` に載せた。開き方は [DB の口](../design/db-port.md) §12。

| 保管庫 | 置き場 | 書くプロセス |
| --- | --- | --- |
| 観測 (`observations.sqlite`) | env `CONCORDIA_ARTIFACT_ROOT` の直下 (Cc の作業ディレクトリの外) | 受け取りの別サービス (`concordia-cloud-artifact`) と本体の Discord の中継 |
| AWS の実行の台帳 (`cloud-work/aws/runs.sqlite`) | 本体の DB と同じディレクトリの `cloud-work/aws/` | 本体 |
| Colab の実行の台帳 (`cloud-work/colab/colab-runs.sqlite`) | 本体の DB と同じディレクトリの `cloud-work/colab/` | 本体・サイトの実行役 |
| GLab-UnityHub (`glab-unity-hub.sqlite`) | env `GLAB_UNITY_HUB_DB_PATH` (既定は本体の DB と同じディレクトリ) | GLab-UnityHub の worker と本体の PR フック |

夜の掃除は本体 (`src/retention/side-store-retention.ts`) が行う。ファイルの無い保管庫は作らずに飛ばす。開けなかった保管庫は
`<保管庫>-open` の失敗として記録し、ほかの保管庫と本体の手順は続ける。掃除の後に各保管庫の WAL を切り詰める (§6.2 と同じ)。
どのファイルも `secure_delete` で開く。

### 8.1 観測 (`observations.sqlite`)

| 対象 | 消し方 | 期間 |
| --- | --- | --- |
| 手順の要約・質問・人の回答の本文 (`observation_runs.state`、`observation_events` の `message`) | 空にする。画像も消す | 実行の終わりか最後の受信・回答から 30 日 |
| 画像 (`observation_previews`) | 消す | Discord へ届けてから 7 日 |
| run の行と回答者の Discord ID | イベント・画像ごと消す | 最後の受信・回答から 180 日 |
| 本体の DB の配達の対応 (`discord_config` の `cloud_observation_*`) | 消す | run が消えたとき (同じ 180 日) |

- 本文を消した run は、受け取り・回答・画像を受け付けない (`observation_expired`)。一覧にも出さない。
- 同時に持つ run の上限 (200) は本文を消していない run だけを数える。期限で本文が消えれば、新しい run を受け付けられる
  (以前は消す手段が無く、200 に達すると受け取りが止まる作りだった)。

### 8.2 AWS の実行の台帳 (`cloud-work/aws/runs.sqlite`)

| 対象 | 消し方 | 期間 |
| --- | --- | --- |
| 実行の引数 (`inputs`) | 空にする | 解放から 30 日 (いまの行は引数を持たない。持たせたときの守り) |
| 解放を確かめた行 (投入を断られたか、解放が confirmed / not_allocated) | 消す | 解放から 180 日 |
| 未解放・解放が未確認の行 | 消さない | — (消すと二重の投入や枠の取り違えになる) |
| 提案 (`aws_proposals`、引数を含む) | 消す | 期限 (15 分) |

### 8.3 Colab の実行の台帳 (`cloud-work/colab/colab-runs.sqlite`)

本文は持たない。解放した行は解放から 180 日で消す。動いている行は消さない。

### 8.4 GLab-UnityHub (`glab-unity-hub.sqlite`)

| 対象 | 消し方 | 期間 |
| --- | --- | --- |
| 仕様の下書きの本文 | 空にする | 判定から 90 日 |
| 人の審査コメント | NULL | 30 日 |
| 審査した人 (`reviewed_by`) | NULL | 180 日 |
| 下書きの行 | 消す | 1 年 |
| トークン | 消す | 期限切れ・失効から 180 日 |
| 監査のマスク済み IP と国 | NULL | 30 日 |
| 監査の行 | 消す | 180 日 |
| 終わった仕様のジョブ | 消す | 30 日 |
| カリオペの生成物 | 上書き | 期限なし (人の文章を持たない) |

### 8.5 期間の値

期間は保管庫の持ち主の決定 (2026-12-10) で、env では変えない (`SIDE_STORE_RETENTION_DAYS`)。

### 8.6 人単位の書き出し・削除 (`/v1/privacy`) に足したもの

`src/retention/side-store-personal-data.ts`。本体の DB の削除を済ませた後に、別の保管庫を順に開いて消す。

| platform | 保管庫 | 書き出し | 削除 |
| --- | --- | --- | --- |
| `discord` | `cloud_observation_answers` | 質問と回答の本文・時刻 | 回答の本文を空、回答者を `redacted` |
| `discord` | `glab_unity_tokens` | 識別子・ラベル・時刻 (ハッシュは出さない) | 行を消す (接続中の WS は次の要求で切れる) |
| `discord` | `glab_unity_audit` | 時刻・種類・操作・結果・国・マスク済み IP | 人を `redacted`、IP・国・詳細を NULL |
| `discord` | `glab_unity_spec_drafts` | 審査した下書きと審査コメント | 審査した人と審査コメントを NULL |
| `cernere` | `cloud_aws_runs` / `cloud_colab_runs` | 実行の識別子・時刻・組織 | 解放を確かめた行の依頼者を `redacted`。動いている行は残す |

- AWS と Colab の依頼者は Web の SSO (Cernere) の user ID で持つので platform `cernere` で引く (英数字と `._:-`、128 文字まで)。
- 動いている行は `retained` に `reason_kind: "unreleased_cloud_run"`・`expires_at: null` で挙げる。解放の後にもう一度削除するか、
  解放から 180 日で消える。
- ファイルの無い保管庫は 0 件。開けなかった保管庫は `incomplete` に挙げる (本体の削除は戻さない)。
- `not_covered` に足したもの: 観測の手順の要約と質問 (人と結び付けて引けない。30 日)、AWS の提案の入力 (15 分)、
  GLab の下書き本文 (PR の作者の文章を含みうる。1 年)。各保管庫の WAL は本体と同じ行にまとめた。
