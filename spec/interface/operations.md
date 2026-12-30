---
type: interface
title: "作業の運営の API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# 作業の運営の API

一覧と共通の決まりは [README.md](README.md)。タスクの一覧と棚卸し、スプリント、定時ジョブと外のエージェントへの指令、
オートループ、案件 (Director)、デイリーゴール、ナレッジ、リアクションの設定を扱う。

## 共通

- **違う method と知らない下の道は、ほとんどが 405 でなく 404** で返る。405 を返すのは `auto-loop` の口だけ。
- 書く口は、機能ごとの環境変数 (旗) が `1` のときだけ動く。切なら 503 `<機能>_disabled`。読む口は切でも動く。DB が無ければ 503 `<機能>_unavailable`。例外は各節に書く。
- `no-store` と書いた口は `cache-control: no-store` を付ける。
- `taskflow` の口は作業の列で答える。ほかの口は、受け付けの糸が DB を読んでそのまま答える。
- 「この機械の中だけ」は、loopback から来て、`origin`・`sec-fetch-site`・`forwarded`・`x-forwarded-for`・`cf-connecting-ip` がどれも無い要求だけを通す決まり。ブラウザと中継を断る。外れたら 403 `local service integration only`。

## taskflow.overview

| 項目 | 内容 |
|---|---|
| 目的 | Actio のタスクを、状態ごとの件数と一緒に見る |
| 口 | `GET /v1/taskflow/overview`。`HEAD` は 404 |
| 認証と認可 | 入口 |
| 副作用 | なし。Actio を読むのは裏の糸で、この口は手元の写しを返す |

要求 (query):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `project` | string | 任意 | プロジェクト。前後の空白を除き、小文字にして比べる |
| `status` | string | 任意 | `pending` / `delegated` / `done` / `cancelled` |
| `team_id` | string | 任意 | C++ 版のタスクはチームを持たないので、指定すると必ず 0 件 |
| `subsidiary_id` | string | 任意 | 1〜120 字。`head_office` と一緒に使えない |
| `head_office` | string | 任意 | `1` だけ (本社の分) |

応答: `200` (`no-store`)。

| 項目 | 型 | 内容 |
|---|---|---|
| `generated_at` | integer | 作った時刻 (秒) |
| `counts` | object | `total` `pending` `delegated` `done` `cancelled`。`ci_failure` と `ci_pending` は常に 0 |
| `tasks[]` | array | `path` (`actio:<ID>`) `repo_path` `title` `task` `project` `kind` `status` `created` (`YYYY-MM-DD`) `ci_status` (常に `unknown`) `execution` (`state` は常に `not_started`)、あれば `subsidiary_id` `issued_by_session_id` `working_session_id`。`assignee` `source_session` `session_status` `parent_session_id` `child_session_id` `delegation_run_id` `delegation_status` `team_id` `pr` は常に `null` |
| `partial_reason` | string | 途中までしか読めなかったときだけ |
| `fetched_at` | string \| null | 写しを取った時刻。まだ取れていなければ `null` |
| `refreshing` / `stale` | boolean | 読み直している / 写しが古い |
| `refresh_error` | string \| null | 最後の読み直しの失敗の code |

写しは 30 秒間新しいとみなす。失敗の後は 5 秒空ける。写しが 1 つも無い範囲だけ、400 ms まで待つ。写しは 64 の範囲まで。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_status` / `invalid_subsidiary_id` / `invalid_head_office` / `conflicting_organization_scope` | 400 | query が合わない | 直して呼ぶ |
| `taskflow_unavailable` | 503 | タスクの一覧を持たない構成 | 設定を直す |

Actio の失敗は status でなく `refresh_error` に出る。画面は `refresh_error` と `stale` を必ず見る。

| 受け入れケース | 期待 |
|---|---|
| Actio が止まり、前の写しがある | 200。前の写しと `stale: true`、`refresh_error` |
| `status=x` | 400 `invalid_status` |

テスト済み: `taskflow_routes_test.cpp`、`taskflow_test.cpp`。

## taskflow.triage

| 項目 | 内容 |
|---|---|
| 目的 | 棚卸し 1 日分の結果と、閉じる案の進みを見る |
| 口 | `GET /v1/admin/taskflow-triage` |
| 認証と認可 | **閲覧** |
| 副作用 | なし |
| 旗 | `CONCORDIA_ACTIO_TRIAGE=1`。切なら記録があっても 404 |

要求: query の `date` (`YYYY-MM-DD`)。省略か空なら最新の日。

応答: `200` (`no-store`)。

| 項目 | 型 | 内容 |
|---|---|---|
| `date` / `started` | string / integer | 業務日 (日本時間) と、始めた時刻 (ms) |
| `status` | string | `scanning` (読んでいる) / `ready` (保存した) / `interrupted` (途中で終わった) |
| `report` / `summary` | object \| null / string \| null | プロジェクトごとの分類と、その要約の文。`ready` でなければ `null` |
| `delivery` | string | Discord への知らせ。`pending` / `unconfirmed` (送ったか分からない) / `sent` |
| `proposals[]` | array | `id` `project` `label` `decision` (`pending` / `held` / `approved` / `applying` / `finished`) `cardClaimed` `resultClaimed` `interrupted` `cancelled` `changed` `unknown` (件数) と `items[]` |
| `proposals[].items[]` | array | `task` `title` `reason`、重複なら `keep` (残すタスク)、`outcome` (`null` / `cancelled` / `changed` / `unknown`) |

| `error` の文 | status | 条件 |
|---|---|---|
| 日付は YYYY-MM-DD で指定してください。 | 400 | 日付の形が違う |
| 棚卸しの記録がありません。 | 404 | その日の記録が無い、または旗が切 |

| 受け入れケース | 期待 |
|---|---|
| 記録の無い日を指定する | 404 |
| 読んでいる途中 | 200 で `status: "scanning"`、`report` は `null` |

テスト済み: `taskflow_routes_test.cpp`。

## taskflow.triage-run

| 項目 | 内容 |
|---|---|
| 目的 | 今日の棚卸しを、毎日の時刻 (日本時間 08:00) を待たずに始める |
| 口 | `POST /v1/admin/taskflow-triage/run`。本文は見ない |
| 版 | 契約の版 1 |
| 認証と認可 | **管理** |
| 副作用 | 今日の行を予約し、Actio を読み、結果と確認の一覧を DB に置き、閉じる案の管制カードを作り、報告のチャンネルに要約を 1 通出す (30 秒ごとの見回り)。Actio には書かない |
| `waitMs` | 1000 (既定) |
| `timeoutMs` | 900000 (提案)。コードに全体の期限は無い。最悪でも紐付け 36 件まで収まる値 (90 秒 + 36 ÷ 4 × 90 秒) |
| `retainMs` | 3600000 (既定)。結果そのものは DB に残り、[`taskflow.triage`](#taskflowtriage) で読める |
| `durable` | `true`。ただし今は途中で落ちると再開せず、`interrupted` で終わる |
| `cancel` | `none` |
| 同時に進める数 | 1。その日に 1 回だけ |

要求: なし。

```
taskflow.triage-run
├─ reserve                         その日の行を予約する
├─ bindings   after: reserve       Actio の紐付けを読む
├─ scan × 本社の紐付けの数          after: bindings。並列は 4 まで
├─ save       after: scan 全部     結果を 1 回で保存する
└─ cards      after: save          閉じる案のカードを出す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `reserve` | - | 必須 | `date` | 予約済みなら何もしない | 自分 (DB) | 上限なし |
| `bindings` | `reserve` | 任意 | 紐付けの件数 | 読めなければ `discoveryFailed: true` を記録し、0 件で進む | Actio `GET /api/projects/cc` など | 上限 90 秒 |
| `scan` (`key` は紐付け) | `bindings` | 任意 | プロジェクト 1 つの分類と案 | `timeout` / `unavailable`。`report` に残り、その日はやり直さない | Actio `GET /api/tasks` | 上限 90 秒 |
| `save` | `scan` | 必須 | なし (結果は DB) | DB の失敗。`interrupted` になる | 自分 (DB) | 上限なし |
| `cards` | `save` | 任意 | 出したカードの数 | 失敗しても 30 秒ごとの見回りが出し直す | 自分 (DB) | 上限なし |

- 深さは 2。単位の数は 4 + 紐付けの数。上限の 256 に収めるには、紐付けは 251 件まで (根を 1 と数える)。今のコードに件数の上限は無い。
- `scan` が 1 つ失敗しても、ほかの `scan` は最後まで進める。
- 途中の結果は出さない。`save` が済むまで、結果は使えない。

今の応答: `202` で `date` (string) と `report` (結果を読む道)。**2 回目も同じ 202** で、始まったかどうかは分からない。進みは [`taskflow.triage`](#taskflowtriage) の `status` で見る。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| (文) この拠点では棚卸しを実行できません。 | 409 | 旗が切 | 旗を入れる |

| 状態 | どうなるか |
|---|---|
| 今日まだ始めていない | 始める |
| 読んでいる、または終わった | 何もしない。送り直してよい |
| 途中で落ちた (`interrupted`) | その日は始められない。翌日の見回りを待つ |

| 受け入れケース | 期待 |
|---|---|
| 規定時間内に全部読める | `ok`。以後 [`taskflow.triage`](#taskflowtriage) が `ready` |
| 規定時間を過ぎる | `pending` の後、`cards` まで済んで `ok` |
| 1 つのプロジェクトが 90 秒を過ぎる | 根は `ok`。そのプロジェクトだけ `error: "timeout"` |
| 旗が切 | 409 |

テスト済み: `taskflow_routes_test.cpp` (202 と 409)、`taskflow_test.cpp` (持ち時間、読み取り、カード)。

## taskflow.confirmations

| 項目 | 内容 |
|---|---|
| 目的 | 「できているか人が確かめるタスク」の一覧を、プロジェクトごとの件数で見る |
| 口 | `GET /v1/admin/taskflow-confirmations` |
| 認証と認可 | この口だけの決まり。SSO の owner / admin か、`localhost`・`127.0.0.1`・`[::1]` を宛先にした loopback (転送のヘッダーが無い物)。**管理トークンでは通らない** |
| 副作用 | なし |
| 旗 | `CONCORDIA_ACTIO_TRIAGE=1`。切なら `sheet` が `null` |

要求: query の `date` (`YYYY-MM-DD`)。省略なら最新の日。**空文字は 400** ([`taskflow.triage`](#taskflowtriage) と違う)。

応答: `200` (`no-store`)。`sheet` (記録が無ければ `null`):

| 項目 | 型 | 内容 |
|---|---|---|
| `date` `ready` `discoveryFailed` | string / boolean / boolean | 業務日、保存済みか、紐付けを読めなかったか |
| `status` | string | `ready` / `scanning` / `interrupted` |
| `pageSize` | integer | 常に 25 |
| `projects[]` | array | `id` (整数) `name` `error` (`null` / `timeout` / `unavailable`) `total` `unknown` (結果が不明の数) `queued` (反映待ちの数) |

エラー: 403「管理者のみ確認できます。」、400「日付は YYYY-MM-DD で指定してください。」。

| 受け入れケース | 期待 |
|---|---|
| 転送のヘッダーが付いた loopback | 403 |
| 旗が切 | 200 で `sheet: null` |

テスト済み: `taskflow_routes_test.cpp`。

## taskflow.confirmation-page

| 項目 | 内容 |
|---|---|
| 目的 | 1 つのプロジェクトの確認するタスクを、25 件ずつ見る |
| 口 | `GET /v1/admin/taskflow-confirmations/:date/projects/:project` |
| 認証と認可 | [`taskflow.confirmations`](#taskflowconfirmations) と同じ |
| 副作用 | なし |

要求: path の `date` と `project` (一覧の `id`)、query の `page` (0 から。省略は 0)。

応答: `200` (`no-store`) で `items[]`。

| 項目 | 型 | 内容 |
|---|---|---|
| `taskId` `title` `revision` `prs[]` | string / string / string / array | タスクと、棚卸しで見た版 (64 桁の 16 進)、PR |
| `outcome` | string \| null | `null` (未回答) / `queued` / `done` / `problem` / `changed` (版が変わっていて書かなかった) / `unknown` |
| `decisionId` `action` `note` `actor` `at` | string / string / string / string / integer | 送った答え。未回答ならどれも `null`。`action` は `confirmed` / `problem`、`at` は ms |

エラー: 400「一覧の指定が無効です。」、403 (上と同じ)、404「プロジェクトの記録がありません。」。

| 受け入れケース | 期待 |
|---|---|
| `page` が件数を超える | 200 で `items: []` |
| 知らない `project` | 404 |

テスト済み: `taskflow_routes_test.cpp` (認可、query の読み方、404)。

## taskflow.confirmation-submit

| 項目 | 内容 |
|---|---|
| 目的 | 確かめた結果をまとめて送り、Actio のタスクに反映する |
| 口 | `POST /v1/admin/taskflow-confirmations/:date/projects/:project` |
| 版 | 契約の版 1 |
| 認証と認可 | [`taskflow.confirmations`](#taskflowconfirmations) と同じで、さらに `sec-fetch-site: same-origin` と、`origin` が宛先と同じことが要る |
| 副作用 | 答えを DB に積み、3 秒ごとの見回りが Actio のタスクを書き換える (`confirmed` は `done` に、`problem` は `open` のまま印を付ける) |
| 大きさ | 128 KiB。超えたら 413 (本文は文) |
| `waitMs` | 1000 (既定) |
| `timeoutMs` | 900000 (提案)。1 件は Actio への 3 回の要求で上限 30 秒、25 件で 750 秒。前の頁の待ちがあれば延びる |
| `retainMs` | 3600000 (既定)。結果は DB に残り、[`taskflow.confirmation-page`](#taskflowconfirmation-page) で読める |
| `durable` | `true`。待っている答えは再起動の後も続く。書いている途中で落ちた物は `unknown` になる |
| `cancel` | `none` |
| 同時に進める数 | 反映は 1 本ずつ |

要求 (`application/json` だけ、知らない項目は断る): `selections` (1〜25 件、`taskId` の重複は不可)。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `selections[].taskId` | string | 必須 | 1〜128 字 |
| `selections[].revision` | string | 必須 | 一覧の `revision` (小文字の 16 進 64 桁) |
| `selections[].action` | string | 必須 | `confirmed` / `problem` |
| `selections[].note` | string | 必須 | `confirmed` は空文字、`problem` は前後の空白を除いて 1〜1000 字 |

```
taskflow.confirmation-submit
├─ accept                       答えを積む
└─ apply × 選んだ件数 (25)       after: accept。1 本ずつ順に
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `accept` | - | 必須 | `accepted` `skipped` | 409、400 | 自分 (DB) | 上限なし |
| `apply` (`key` は `taskId`) | `accept` | 任意 | `outcome`: `done` / `problem` / `changed` / `unknown` | `unknown` は書いたかどうか分からない。`retryable` は偽 | Actio `GET` → `PATCH` → `GET /api/tasks/:id` | 上限 30 秒 |

- 深さは 2、単位の最大は 27。1 件の失敗で、残りは止めない。
- 途中の結果は確定した物なので、頁の表示に使ってよい。

今の応答: `202` で `accepted` と `skipped` (件数)。一覧に無いタスク、版の違うタスク、もう答えたタスクは `skipped` に数える。**どれが `skipped` かは返らない**ので、頁を読み直して見る。

| `error` の文 | status | 条件 | 復旧 |
|---|---|---|---|
| 同じオリジンの Web 画面から送信してください。 | 403 | オリジンが合わない | 画面から送る |
| (本文は文) | 415 | `application/json` でない | 型を直す |
| 確認結果の指定が無効です。 | 400 | 本文が合わない | 直して送る |
| この拠点では受け付けられません。 | 409 | 旗が切 | 旗を入れる |

| 状態 | 送り直すと |
|---|---|
| 未回答 | 積む |
| `queued`、書いている途中、`done` | 積まない (`skipped`)。二重にならない |
| `problem`、`changed` | 同じ版には 1 回しか答えられないので積まない。次の棚卸しの、新しい版に答える |
| `unknown` | 新しい版でも積まない。Actio のタスクを人が見て決める |

| 受け入れケース | 期待 |
|---|---|
| 規定時間内に全部書ける | `ok` と件数ごとの `outcome` |
| 25 件で規定時間を過ぎる | `pending` の後、全部の `apply` が済んで終わる |
| 1 件だけ版が変わっていた | その件は `changed`、ほかは `done` |
| 同じ内容を 2 回送る | 2 回目は `accepted: 0` |

テスト済み: `taskflow_routes_test.cpp` (オリジン、型、本文、409)、`taskflow_test.cpp` (反映と読み戻し)。

## sprints.list

| 項目 | 内容 |
|---|---|
| 目的 | Actio から届いたスプリントの今の様子を見る |
| 口 | `GET /v1/control/sprints` |
| 認証と認可 | 入口 |
| 副作用 | なし |

要求: なし。

応答: `200` で `sprints[]`。`dialogue_key` `team_id` `sprint_id` `sprint_name` `phase` (`planning` / `implementation` / `acceptance` / `retrospective` / `next_planning`)
`held` `closed` (boolean) `task_count` (integer) `summary` (600 字まで) `actio_path` `revision` (integer)。

エラー: 503 `sprint_dialogues_unavailable` (DB が無い)。旗が切でも読める。

| 受け入れケース | 期待 |
|---|---|
| 届いた物が無い | 200 で `sprints: []` |
| 届いた後 | `phase` と `revision` が最後の版と同じ |

テスト済み: `sprints_test.cpp`。

## sprint-dialogues.get

| 項目 | 内容 |
|---|---|
| 目的 | 送った 1 件が Discord へ届いたかを見る |
| 口 | `GET /v1/sprint-dialogues/:key` |
| 認証と認可 | この機械の中だけ (「共通」) |
| 副作用 | なし |

要求: path の `key` (`actio:<teamId>:<sprintId>` を URL に入れる形にした物)。

応答: `200` (`no-store`) で `dialogue`: `dialogueKey` `revision` `deliveryStatus` (`pending` / `delivered` / `failed` / `unknown`) `lastError` (無ければ `null`) `threadUrl` (スレッドがまだ無ければ `null`)。

エラー: 404 `dialogue not found`、503 `sprint_dialogues_unavailable`。

| 受け入れケース | 期待 |
|---|---|
| 送ったすぐ後 | `deliveryStatus: "pending"` |
| ブラウザから呼ぶ | 403 |

テスト済み: `sprints_test.cpp`。

## sprint-dialogues.publish

| 項目 | 内容 |
|---|---|
| 目的 | Actio が、スプリントの今の様子を Cc に渡す。Cc は Discord のフォーラムに出す |
| 口 | `PUT /v1/sprint-dialogues/:key` |
| 認証と認可 | この機械の中だけ |
| 副作用 | 1 件を最新の版で置き換え、配達を予約する。配達は裏の見回り (3 秒ごと) |
| 大きさ | 口の上限は 5 MiB だが、共通の 1 MiB が先に効く |
| 旗 | `CONCORDIA_SPRINT_DIALOGUES=1` |

要求 (知らない項目は断る):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `version` | integer | 必須 | 1 |
| `dialogueKey` | string | 必須 | 1〜420 字。`actio:<teamId>:<sprintId>` で、path の `key` と同じ |
| `teamId` / `sprintId` | string | 必須 | 1〜200 字 |
| `sprintName` | string | 必須 | 前後の空白を除いて 1〜200 字 |
| `phase` | string | 必須 | [`sprints.list`](#sprintslist) の 5 つ |
| `revision` | integer | 必須 | 1 以上 |
| `sourceFingerprint` | string | 必須 | 16 進 64 桁 |
| `held` / `closed` | boolean | 必須 | - |
| `reason` / `summary` | string | 必須 | 4000 字 / 24000 字まで |
| `taskIds` | array | 必須 | 5000 件まで、1 件 1〜200 字 |
| `actioPath` | string | 必須 | `/tasks/planning` で始まる 1000 字まで |

応答: `200` で `dialogue` ([`sprint-dialogues.get`](#sprint-dialoguesget) と同じ)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid sprint projection` | 400 | 本文か `key` が合わない | 直す。送り直さない |
| (文) 提示内容が更新されています。最新の版を確認してください。 | 409 | 古い版、または同じ版で中身が違う | 新しい版を作って送る |
| `sprint_dialogues_disabled` | 503 | 旗が切 | 旗を入れてから送る |

状態: 同じ版で同じ中身なら、何度送っても同じ答えで、配達は増えない。新しい版は前の版を置き換え、配達をやり直す。

| 受け入れケース | 期待 |
|---|---|
| 版 1 を 2 回送る | どちらも 200、配達は 1 回 |
| 版 2 の後に版 1 を送る | 409 |

テスト済み: `sprints_test.cpp`。

## sprint-dialogues.events

| 項目 | 内容 |
|---|---|
| 目的 | Discord で人が押したボタンを、Actio が取りに来る |
| 口 | `GET /v1/sprint-dialogues/events` |
| 認証と認可 | この機械の中だけ |
| 副作用 | なし。受け取りは [`sprint-dialogues.ack`](#sprint-dialoguesack) で返す |

要求: query の `limit` (1〜100、既定 100。範囲の外は近い端に寄せる)。

応答: `200` (`no-store`) で `events[]`。まだ受け取っていない物を古い順に返す。

`eventId` `dialogueKey` `teamId` `sprintId` `revision` `sourceFingerprint` `action` `reason` `taskIds[]` `actor` (`discordUserId` `discordGuildId`) `occurredAt`。

エラー: 共通だけ。

| 受け入れケース | 期待 |
|---|---|
| 受け取りを返す前にもう 1 度読む | 同じ物が返る。`eventId` で重なりを除く |
| 受け取りを返した後 | その 1 件は出ない |

テスト済み: `sprints_test.cpp`。

## sprint-dialogues.ack

| 項目 | 内容 |
|---|---|
| 目的 | Actio が、押された操作を反映したか断ったかを返す |
| 口 | `POST /v1/sprint-dialogues/events/:id/ack` |
| 認証と認可 | この機械の中だけ |
| 副作用 | その 1 件を受け取り済みにし、結果を Discord のスレッドに出す |
| 旗 | `CONCORDIA_SPRINT_DIALOGUES=1` |

要求 (知らない項目は断る): `outcome` (`applied` / `rejected`、必須) と `reason` (前後の空白を除いて 1〜4000 字、必須)。

応答: `200` で `{"ok": true}`。

エラー: 400 `invalid acknowledgement`、404 `event not found`、409 (前と違う内容で返した)、503 `sprint_dialogues_disabled`。

状態: 同じ内容なら何度返しても 200。違う内容は 409 で、最初の内容が残る。

| 受け入れケース | 期待 |
|---|---|
| 同じ内容を 2 回返す | どちらも 200 |
| `applied` の後に `rejected` | 409 |

テスト済み: `sprints_test.cpp`。

## jobs.list

| 項目 | 内容 |
|---|---|
| 目的 | 定時ジョブと、頼む相手の割り当てを見る |
| 口 | `GET /v1/admin/cron-jobs` |
| 認証と認可 | 閲覧 |
| 副作用 | なし。設定の表が無い構成では、口そのものが無く 404 |

要求: なし。

応答: `200` で `jobs[]` (6 件)。`name` `cron` (日本時間) `default_call_name` `call_name` `agent` (`""` は宛先なし、`dots` / `duet` / `muse` / `grok` / `gemini`) `agent_supported` (常に `true`)。

| `name` | `cron` |
|---|---|
| `ludiars-status-daily` | `0 3 * * *` |
| `ludiars-review-weekly` | `40 4 * * 1` |
| `ai-note-biweekly-review` | `10 6 1,15 * *` |
| `deps-sweep-daily` | `10 7 * * *` |
| `quaestor-mail-sweep` | `40 9,12,18 * * *` |
| `kaizen-daily` | `0 9 * * *` |

宛先が `""` のジョブは、その時刻になっても何も出さない。

| 受け入れケース | 期待 |
|---|---|
| 宛先を決めていない | `agent: ""` で 6 件 |
| loopback でも SSO でもない相手 | 403 `loopback_only` |

テスト済み: `cron_agents_test.cpp`。

## jobs.set-agent

| 項目 | 内容 |
|---|---|
| 目的 | 定時ジョブを頼む外のエージェントを決める |
| 口 | `PUT /v1/admin/cron-jobs/:name/agent` |
| 認証と認可 | 管理 |
| 副作用 | 設定を 1 つ書く。次の回から効く。出してある指令は変わらない |
| 大きさ / 旗 | 256 KiB / `CONCORDIA_CRON_AGENTS=1` |

要求: `agent` (必須)。`""` か `null` で宛先なし、または `dots` / `duet` / `muse` / `grok` / `gemini`。

応答: `200` で `job` (`name` `agent` `agent_supported`)。

エラー: 400 (本文か、知らないエージェント)、404 `unknown cron job: <名前>`、503 `cron_agents_disabled`。

状態: 同じ値を何度書いても同じ。

`PUT /v1/admin/cron-jobs/:name` (TS 版で予定や呼び名を変えた口) は、C++ 版では常に 404。

| 受け入れケース | 期待 |
|---|---|
| `agent: "muse"` | 200。[`jobs.list`](#jobslist) に出る |
| 旗が切 | 503 |

テスト済み: `cron_agents_test.cpp`。

## jobs.fallback / jobs.set-fallback

| 項目 | 内容 |
|---|---|
| 目的 | 外のエージェントが受け取らないとき、送り直しを使い切って失敗にするまでの分数を見る、決める |
| 口 | `GET /v1/admin/cron-jobs-agent-fallback`、`PUT` 同じ道 |
| 認証と認可 | `GET` は閲覧、`PUT` は管理 |
| 副作用 | `PUT` だけ。設定を 1 つ書く |
| 旗 | `PUT` は `CONCORDIA_CRON_AGENTS=1` |

要求 (`PUT`): `minutes` (整数、1〜10080、必須)。応答: どちらも `200` で `minutes` (既定 180)。

送り直しは、上限の 1/6・2/6・3/6 の間を空けて 3 回まで (既定なら 30 分・60 分・90 分)。

エラー: 400 (値が範囲の外)、503 `cron_agents_disabled`。状態: 何度書いても同じ。

| 受け入れケース | 期待 |
|---|---|
| `minutes: 0` | 400 |
| `minutes: 60` | 200。次の送り直しから 10 分・20 分・30 分 |

テスト済み: `cron_agents_test.cpp`、`cron_retry_test.cpp`。

## 指令の口

外のエージェントが指令を取りに来て、結果を返す口 (`instructions.*`) は [requests.md](requests.md#instructionspoll) にある。指令を足すのは定時ジョブだけ。

## auto-loop.status

| 項目 | 内容 |
|---|---|
| 目的 | オートループの切り替え、件数、枠と、渡せない理由を見る |
| 口 | `GET /v1/admin/auto-loop` |
| 認証と認可 | 閲覧 |
| 副作用 | なし。Actio は裏の見回り (15 秒ごと) が読み、この口は待たない |

要求: なし。応答: `200` (`no-store`)。

| 項目 | 型 | 内容 |
|---|---|---|
| `projects[]` | array | `code` `project` `enabled` `counts` |
| `categories[]` | array | `label` `enabled` `available` `counts` |
| `counts` / `totals` | object | `waiting` `processing` `humanReply` `implementedReview` `failed` `timedOut` (件数) |
| `stampede` | boolean | 枠を広げて一気に進める切り替え |
| `slots` | object | `used` と `limit` |
| `reportTime` / `timeZone` | string | `04:00` / `Asia/Tokyo` |
| `tasksState` / `categoriesState` | string | `loading` (まだ読めていない) / `ready` / `stale` (前の写し) |
| `effective` | object | `running` (boolean) と `reasons[]` (`code` は `auto_loop_disabled` / `scheduler_not_running` / `no_runner`、`text`) |

エラー: 503 `auto_loop_unavailable`。旗 (`CONCORDIA_AUTO_LOOP=1`) が切でも読め、`effective.running` が `false` になる。

| 受け入れケース | 期待 |
|---|---|
| 旗が切 | 200 で `reasons` に `auto_loop_disabled` |
| Actio をまだ読めていない | 200 で `tasksState: "loading"` |

テスト済み: `auto_loop_test.cpp`、`auto_loop_flow_test.cpp`。

## auto-loop.project / auto-loop.category / auto-loop.stampede

| 項目 | 内容 |
|---|---|
| 目的 | プロジェクト、Actio のカテゴリ、スタンピードの切り替えを人が変える |
| 口 | `PUT /v1/admin/auto-loop/:code`、`PUT …/categories/toggle`、`PUT …/mode/stampede` |
| 認証と認可 | 管理。人だけの操作なので `mcp` と鍵では呼べない。別サイトのブラウザは 403 `cross-site request` |
| 副作用 | 切り替えを 1 つ書く。入れると、次の巡回から AI に作業が渡る。切っても、渡した作業は止まらない |
| 大きさ / 旗 | 1024 バイト (413、本文は文) / `CONCORDIA_AUTO_LOOP=1` |

要求 (`application/json` だけ): 3 つとも `enabled` (boolean、必須)。`category` は `label` (Actio のカテゴリの名前、必須) も。

応答: `200`。`project` は `code` `enabled`、`category` は `label` `enabled`、`stampede` は `stampede` (boolean)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `enabled must be a boolean` | 400 | 本文が合わない | 直す |
| `application/json required` | 415 | 型が違う | 直す |
| `project not found` / `category not found` | 404 | 登録に無い | 一覧を読み直す |
| `category list unavailable` | 503 | カテゴリをまだ読めていない | 少し待って送り直す |
| `auto_loop_disabled` | 503 | 旗が切 | 旗を入れる |

状態: 同じ値を何度書いても同じ。返事を失ったら送り直してよい。

| 受け入れケース | 期待 |
|---|---|
| 管理トークンが無い | 401 |
| `enabled: "yes"` | 400 |
| 同じ値を 2 回書く | どちらも 200 |

テスト済み: `auto_loop_test.cpp`、`auto_loop_flow_test.cpp`。

## cases.list

| 項目 | 内容 |
|---|---|
| 目的 | 案件と、工程が止まっている理由を並べて見る |
| 口 | `GET /v1/director/cases` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求 (query): `team_id` (任意)、`limit` (1〜500、既定 200。読めない値は 200 とみなす)。

応答: `200` で `cases[]`。

| 項目 | 型 | 内容 |
|---|---|---|
| `case` | object | `id` `title` `goal` `project` `session_id` `team_id` `created_at` `updated_at`。`session_id` と `team_id` は無ければ `null` |
| `steps[]` | array | `id` `sequence` `kind` `title` `status` `blocked_reason` |
| `steps[].kind` | string | `plan` / `decompose` / `delegate` / `implement` / `review` / `confirm` / `complete` |
| `steps[].status` | string | `pending` / `active` / `blocked` / `completed` / `cancelled` |
| `steps[].blocked_reason` | string \| null | `run-missing` / `run-failed` / `human-decision` / `internal-note` / `not-recorded` |

エラー: 503 `director_unavailable`。旗 (`CONCORDIA_DIRECTOR=1`) が切でも読める。

| 受け入れケース | 期待 |
|---|---|
| 案件が無い | 200 で `cases: []` |
| `limit=abc` | 200 で 200 件まで |

テスト済み: `director_test.cpp`。

## cases.get

| 項目 | 内容 |
|---|---|
| 目的 | 案件 1 件の工程と判断を全部見る |
| 口 | `GET /v1/director/cases/:id` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求: path の `id`。応答: `200` で次の 3 つ。

| 項目 | 内容 |
|---|---|
| `case` | [`cases.list`](#caseslist) と同じ |
| `steps[]` | `id` `case_id` `sequence` `kind` `title` `status` `task_path` `delegation_run_id` `local_pr_id` `confirm_run_id` `handoff_note` `created_at` `updated_at`。無い物は `null` |
| `decisions[]` | `id` `case_id` `step_id` `kind` `question` `facts[]` `options[]` `impact` `decision` `instruction` `genius_available` `genius_cards` `created_at` `plan_version` `plan_md_ref` `pending_question_id` `human_answer` `human_answered_at`。設計でなければ `plan_*` は `null`、人の答えが無ければ `human_*` は `null` |

エラー: 404 `not_found`、503 `director_unavailable`。

| 受け入れケース | 期待 |
|---|---|
| 設計を出した案件 | `decisions[]` に `plan_version` のある物が出る |
| 知らない ID | 404 |

テスト済み: `director_test.cpp`。

## cases.issue-signals

| 項目 | 内容 |
|---|---|
| 目的 | チームごとに、止まった工程と進まない案件を集める |
| 口 | `GET /v1/director/issue-signals` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求 (query): `team_id` (1〜200 字、必須)、`days` (既定 30、90 まで)。

応答: `200` で `team_id` `days` `generated_at` `case_count` と、次の 3 つの一覧。

| 項目 | 内容 |
|---|---|
| `blocked_steps[]` | `case_id` `case_title` `step_id` `step_title` `note` (`null` / `run-missing` / `run-failed`) `updated_at` |
| `stalled_cases[]` | `case_id` `title` `updated_at` |
| `budget_exhausted_cases[]` | `case_id` `title` `launched` (起動した回数) |

エラー: 400 `invalid_team_id`。

| 受け入れケース | 期待 |
|---|---|
| `team_id` が無い | 400 |
| 案件の無いチーム | 200 で 3 つとも空 |

テスト済み: `director_test.cpp`。

## cases.create

| 項目 | 内容 |
|---|---|
| 目的 | 案件と、その工程を記録する |
| 口 | `POST /v1/director/cases` |
| 認証と認可 | 管理、または鍵 (`write`) |
| 副作用 | 案件と工程を足す。作業の起動はしない。Discord の案件のカードは、この後で工程の状態が変わったときに書く |
| 旗 | `CONCORDIA_DIRECTOR=1`。切なら 503 `director_disabled` |

要求:

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `title` / `goal` / `project` | string | 必須 | 1〜200 / 1〜4000 / 1〜200 字 |
| `session_id` | string | 任意 | - |
| `team_id` | string \| null | 任意 | 1〜200 字 |
| `steps[]` | array | 必須 | 1〜50 件 |
| `steps[].kind` / `title` | string | 必須 | [`cases.list`](#caseslist) の `kind` / 1〜300 字 |
| `steps[].task_path` / `handoff_note` | string | 任意 | 1000 字 / 4000 字まで |
| `steps[].delegation_run_id` / `local_pr_id` / `confirm_run_id` | string | 任意 | 200 字まで |

応答: `201` で `case` `steps[]` `decisions` (空)。

エラー: 400 `invalid_case` (どの欄が悪いかは返らない)。

状態: **同じ内容でも、送るたびに新しい案件ができる。** 返事を失ったら [`cases.list`](#caseslist) で見てから決める。

| 受け入れケース | 期待 |
|---|---|
| 工程 2 つで作る | 201、`sequence` は 1 から |
| `steps: []` | 400 |

テスト済み: `director_test.cpp`。

## cases.add-step

| 項目 | 内容 |
|---|---|
| 目的 | 案件の最後に工程を足す |
| 口 | `POST /v1/director/cases/:id/steps` |
| 認証と認可 | 管理 |
| 副作用 | 工程を 1 つ足す。案件のカードは書き直さない |
| 旗 | `CONCORDIA_DIRECTOR=1` |

要求: `kind` と `title` (必須)、`task_path` と `handoff_note` (任意)。値域は [`cases.create`](#casescreate) と同じ。

応答: `201` で `step` ([`cases.get`](#casesget) と同じ欄)。

エラー: 400 `invalid_step`、404 `not_found`。

状態: 送るたびに足される。返事を失ったら [`cases.get`](#casesget) で見てから決める。

| 受け入れケース | 期待 |
|---|---|
| 1 つ足す | 201、`status: "pending"` |
| 知らない案件 | 404 |

テスト済み: `director_test.cpp`。

## cases.update-step

| 項目 | 内容 |
|---|---|
| 目的 | 工程の状態と、次の人への引き継ぎを書く |
| 口 | `PATCH /v1/director/cases/:id/steps/:step` |
| 認証と認可 | 管理、または鍵 (`write`) |
| 副作用 | 工程を 1 つ書き換える。状態が変わったときと、`blocked` の引き継ぎが変わったときに、案件のカードを裏で書き直す |
| 旗 | `CONCORDIA_DIRECTOR=1` |

要求: `status` (`pending` / `active` / `blocked` / `completed` / `cancelled`) と `handoff_note` (1〜4000 字か、消すなら `null`)。どちらかは必須。

応答: `200` で `step`。

エラー: 400 `invalid_step`、404 `not_found`、409 `invalid_transition`。

| 今の状態 | 移れる先 |
|---|---|
| `pending` | `active` `blocked` `completed` `cancelled` |
| `active` | `blocked` `completed` `cancelled` |
| `blocked` | `active` `completed` `cancelled` |
| `completed` `cancelled` | なし |

同じ状態への書き直しは通る。返事を失ったら送り直してよい。

| 受け入れケース | 期待 |
|---|---|
| `completed` の工程を `active` に | 409 |
| 同じ `status` を 2 回送る | どちらも 200 |

テスト済み: `director_test.cpp`。

## cases.request-decision

| 項目 | 内容 |
|---|---|
| 目的 | 工程で迷ったことを記録し、人に聞くか自分で決めるかを受け取る |
| 口 | `POST /v1/director/cases/:id/steps/:step/decisions` |
| 認証と認可 | 管理 |
| 副作用 | 判断を 1 つ足す。人に聞くなら工程を `blocked` にし、カードを書き直す |
| 旗 | `CONCORDIA_DIRECTOR=1` |

要求:

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `kind` | string | 必須 | `design` / `priority` / `scope` / `authority` |
| `question` / `impact` | string | 必須 | 4000 字まで |
| `facts[]` | array | 必須 | 30 件、1 件 2000 字まで |
| `options[]` | array | 必須 | 25 件、1 件 80 字まで |

応答: `201` で `decision` と `step`。`decision.decision` は、`authority` と `scope` なら `ask_human` (工程は `blocked`)、ほかは `self_judge`。

エラー: 400 `invalid_decision`、404 `not_found`。

状態: 送るたびに 1 件増える。返事を失ったら [`cases.get`](#casesget) で見てから決める。

| 受け入れケース | 期待 |
|---|---|
| `kind: "scope"` | 201、`ask_human`、工程は `blocked` |
| `kind: "design"` | 201、`self_judge`、工程はそのまま |

テスト済み: `director_test.cpp`。

## cases.submit-plan

| 項目 | 内容 |
|---|---|
| 目的 | 案件の設計を、版を付けて出す |
| 口 | `POST /v1/director/cases/:id/plan` |
| 認証と認可 | 管理 |
| 副作用 | 新しい版を足し、設計の工程を `blocked` (人の答え待ち) にする。状態が変わればカードを書き直す |
| 旗 | `CONCORDIA_DIRECTOR=1` |

要求: `markdown` (1〜100000 字、必須)、`md_ref` (2000 字までか `null`、任意)。

応答: `201` で `decision` (`plan_version` が新しい版) と `step`。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_plan` | 400 | 本文が合わない | 直す |
| `plan_step_not_found` | 404 | `kind: "plan"` の工程が無い | 工程を足す |
| `invalid_transition` | 409 | 「## 受け入れ条件」が無いか空、または設計の工程が終わっている | 節を書く |

状態: 送るたびに版が 1 つ増える。前の版には答えられなくなる。

| 受け入れケース | 期待 |
|---|---|
| 受け入れ条件のある設計 | 201、版 1 |
| 受け入れ条件が無い | 409 |

テスト済み: `director_test.cpp`。

## cases.decide-plan

| 項目 | 内容 |
|---|---|
| 目的 | 人が、設計を承認・差し戻し・破棄する |
| 口 | `POST /v1/director/cases/:id/plan/action` |
| 認証と認可 | 管理。人だけの操作なので `mcp` と鍵では呼べない |
| 副作用 | 答えを記録し、設計の工程の状態を変える。カードを書き直す |
| 旗 | `CONCORDIA_DIRECTOR=1` |

要求: `action` (`approve` / `revise` / `discard`、必須)、`version` (答える版、1 以上、必須)、`instruction` (`revise` では必須、1〜8000 字)。

応答: `200` で `step`。`approve` は `completed`、`revise` は `blocked`、`discard` は `cancelled`。

エラー: 400 `invalid_action`、404 `not_found`、409 `invalid_transition` (最新でない版、もう答えた版)。

状態: 1 つの版に答えられるのは 1 回。返事を失ったら [`cases.get`](#casesget) の `human_answer` を見る。

| 受け入れケース | 期待 |
|---|---|
| 古い版を承認する | 409 |
| `revise` で `instruction` が無い | 400 |

テスト済み: `director_test.cpp`。

## goals.list / goals.get / goals.day

| 項目 | 内容 |
|---|---|
| 目的 | その日のゴールと、見守りの記録を見る |
| 口 | `GET /v1/daily-goals`、`GET /v1/daily-goals/:id`、`GET /v1/daily-goals/days/:date`。`HEAD` は 404 |
| 認証と認可 | この機械の中だけ (「共通」)。公開側も断る |
| 副作用 | なし |
| 旗 | 設定の `daily_goal` を切ると 409 `workflow_disabled` (`workflow` `reason` `setting_key` `env_name` が付く) |

要求: `goals.list` は query の `date` (`YYYY-MM-DD`。省略か空なら全部)。

| 口 | 応答 (`200`、`no-store`) |
|---|---|
| `goals.list` | `goals[]`。新しい順に 100 件まで |
| `goals.get` | `goal`、`checkpoints[]`、`timeline[]` (最後の 20 件)、`card` (無ければ `null`)、`alerts[]` |
| `goals.day` | `day` (無ければ `null`)、`goals[]`、`drafts[]` |

| 物 | 主な欄 |
|---|---|
| ゴール | `id` `date` `project` `repoPath` `goalText` `acceptance` `actioTaskIds` `permissions` (`merge` `test` `service` `deploy`) `confirmedBy` `confirmedAt` `status` `createdAt` `alertCount`。あるときだけ `sessionId` `alertStreakSince` `stopReason` `stoppedBy` `remaining` `sourceMessageId` `acceptanceProgress` |
| ゴールの `status` | `running` / `achieved` / `stopped` / `deadline`。古い行に `confirmed` / `exhausted` / `lost` |
| 点検 | `id` `goalId` `at` `kind` (`judgment` / `judge_failed` / `deadline`、古い行に `progress` / `completion` / `skipped_waiting`) `evidence` `progress` `report` `decision` (`go` / `reached` / `deadline`) `judgment` (AI の見立て。無ければ `null`。`verdict` は `on_track` / `behind` / `stalled`) |
| カード | `deliveryStatus` (`pending` / `delivered` / `unknown` / `failed`) |
| 知らせ | `kind` (`first` / `repeat`) `status` (`pending` / `unknown` / `sent` / `failed`) |
| 日 | `businessDate` `reminderState` (`none` / `queued` / `posted`) `closeState` (`none` / `stopping` / `summarized` / `journaled` / `posted` / `skipped`) `diaryState` `noteState` (`none` / `intent` / `unknown` / `written` / `unwritten` / `skipped`) |
| 下書き | `status` (`open` / `registered` / `expired`) |

エラー: 400 `date must be YYYY-MM-DD`、404 `daily goal not found`、503 `daily_goals_unavailable`。

| 受け入れケース | 期待 |
|---|---|
| 記録が無い | 200 で `goals: []` |
| ほかの機械から | 403 |
| `POST` | 404 |

テスト済み: `daily_goals_runtime_test.cpp`。

## knowledge.channels / knowledge.watch / knowledge.auto-receive

| 項目 | 内容 |
|---|---|
| 目的 | 記事の URL を拾うチャンネルと、自動で受け付けるかを見る、決める |
| 口 | `GET /v1/admin/knowledge-channels`、`POST` 同じ道、`PUT /v1/admin/knowledge-channels/auto-receive` |
| 認証と認可 | `GET` は閲覧、ほかは管理 |
| 副作用 | `POST` と `PUT` だけ。設定を書く |
| 旗 | 書く口は `CONCORDIA_KNOWLEDGE_FLOW=1`。切なら 503 `knowledge_flow_disabled` |

要求: `POST` は `target` (Discord か Slack のチャンネルの URL、または Slack の `T…/C…`) と `enabled` (boolean)。`PUT` は `enabled` (boolean)。どれも必須。

応答: 3 つとも `200` (`no-store`) で `channels[]` (`platform` は `discord` / `slack`、`team`、`channel`) と `autoReceive` (boolean)。

エラー: 400「有効なチャンネルを指定してください」、400「enabled (boolean) を指定してください」。

状態: 同じ値を何度書いても同じ。

| 受け入れケース | 期待 |
|---|---|
| Discord のチャンネルの URL を足す | 200、`channels[]` に出る |
| 読めない `target` | 400 |

テスト済み: `knowledge_test.cpp`。

## knowledge.articles

| 項目 | 内容 |
|---|---|
| 目的 | 取り込んだ記事と評価、返信の配達の状態を見る |
| 口 | `GET /v1/knowledge-flow/articles` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求: なし。**件数の上限と頁は無い。**

応答: `200` (`no-store`)。

| 項目 | 型 | 内容 |
|---|---|---|
| `articles[].id` `url` `title` | integer / string / string | - |
| `articles[].state` | string | `open` (評価の途中) / `review` (人の判断待ち) / `done` |
| `articles[].held` `attempts` `error` | boolean / integer / string \| null | 4 回失敗すると保留 |
| `articles[].decision` | string \| null | `adopt` / `skill` / `skip` |
| `articles[].category` `verdict` `report` | string \| null / string \| null / object \| null | 評価が済むまで `null` |
| `articles[].actions[]` | array | 今できる操作 (`adopt` `skip` `skill` `retry`) |
| `articles[].documents[]` | array | 落とせる資料の名前 (`knowledge` `procedure` `skill`)。採用するまで空 |
| `deliveries[]` | array | 届いていない返信だけ。`seq` と `state` (`unknown` / `failed` / `sending`) |

エラー: 503 `knowledge_flow_unavailable`。

| 受け入れケース | 期待 |
|---|---|
| 評価が済んだ記事 | `state: "review"`、`actions` に `skip` と `retry` がある |
| 4 回失敗した記事 | `held: true`、`actions` は `retry` だけ |

テスト済み: `knowledge_test.cpp`。

## knowledge.review / knowledge.document

| 項目 | 内容 |
|---|---|
| 目的 | 記事の評価を見て操作する 1 枚の画面 / 採用した記事の資料を落とす |
| 口 | `GET /v1/knowledge-flow/review`、`GET /v1/knowledge-flow/articles/:id/<資料>.md` |
| 認証と認可 | 閲覧。画面の中の操作は、画面が管理トークンを聞いて付ける |
| 副作用 | なし |

要求: `<資料>` は `knowledge` (採用したとき) / `procedure` (採用した技術の記事) / `skill` ([`knowledge.skill`](#knowledgeadopt--knowledgeskip--knowledgeskill--knowledgeretry) のとき)。

応答: `review` は `200` の `text/html` (CSP 付き)。資料は `200` の `text/markdown` で、添付として返す。

エラー: 404 `not_found` (記事か資料が無い)、503 `knowledge_flow_unavailable`。

| 受け入れケース | 期待 |
|---|---|
| まだ採用していない記事の `knowledge.md` | 404 |
| 採用した後 | 200 で Markdown |

テスト済み: `knowledge_test.cpp`。

## knowledge.adopt / knowledge.skip / knowledge.skill / knowledge.retry

| 項目 | 内容 |
|---|---|
| 目的 | 記事を採用する、見送る、手順書にする、評価をやり直す |
| 口 | `POST /v1/knowledge-flow/articles/:id/{adopt,skip,skill,retry}`。本文は要らない |
| 認証と認可 | 管理。人だけの操作なので `mcp` と鍵では呼べない |
| 副作用 | 判断を記録する。Memoria への登録、Discord / Slack への返信、AI の再評価は、裏の見回りが後で行う |
| 旗 | `CONCORDIA_KNOWLEDGE_FLOW=1` |

要求: path の `id` だけ。応答: `200` で `{"ok": true}`。

| 操作 | できるとき |
|---|---|
| `adopt` | `review` で、評価が「採用候補」 |
| `skill` | 上に加えて、分類が技術 (`technical`) |
| `skip` | `review` |
| `retry` | `review`、または保留 |

| `error` の文 | status | 条件 |
|---|---|---|
| 現在の状態では操作できません / 操作できません / 採用条件を満たしていません | 409 | 上の表に合わない |
| `not_found` | 404 | 知らない操作。無い記事は 409 |

状態: 2 回目は 409 になる。返事を失ったら、送り直さず [`knowledge.articles`](#knowledgearticles) の `decision` を見る。

| 受け入れケース | 期待 |
|---|---|
| 採用候補を採用する | 200。後で Memoria に入る |
| 同じ操作をもう 1 度 | 409 |

テスト済み: `knowledge_test.cpp`。

## knowledge.retry-delivery

| 項目 | 内容 |
|---|---|
| 目的 | 届かなかった返信を送り直す |
| 口 | `POST /v1/knowledge-flow/deliveries/:seq/retry` |
| 認証と認可 | 管理 |
| 副作用 | その返信を待ちに戻す。送るのは裏の見回り |
| 旗 | `CONCORDIA_KNOWLEDGE_FLOW=1` |

要求: path の `seq` ([`knowledge.articles`](#knowledgearticles) の `deliveries[]`)。応答: `200` で `{"ok": true}`。

エラー: 409「この返信は送り直せません」(`failed` でない)。

状態: `failed` だけ戻せる。`unknown` (届いたか分からない) は、二重になるので戻せない。2 回目は 409。

| 受け入れケース | 期待 |
|---|---|
| `failed` を戻す | 200 |
| `unknown` を戻す | 409 |

テスト済み: `knowledge_test.cpp`。

## リアクションの口に共通の決まり

| 項目 | 内容 |
|---|---|
| 認証と認可 | `GET` は閲覧、書く口は管理 |
| 大きさ / 旗 | 256 KiB / 書く口は `CONCORDIA_REACTIONS=1` (切なら 503 `reactions_disabled`) |
| 設定 | 設定のワークフロー `reaction` を切ると、`GET` も含めて全部 409 `workflow_disabled` (`workflow: "reaction"`)。[`reactions.set-workflow`](#reactionsworkflow--reactionsset-workflow) の `enabled` とは別の切り替えで、戻すのは設定の画面 |
| error の形 | `error` は code でなく英語の文。`reaction-workflow` と `reaction-skill-workflows` の本文の誤りは、項目ごとの誤りの一覧を JSON にした**文字列** |
| 状態 | 書く口はどれも、同じ物を送り直しても同じ結果になる |

## reactions.workflow / reactions.set-workflow

| 項目 | 内容 |
|---|---|
| 目的 | リアクションでの操作を実際に動かすかと、使える人がいるかを見る、決める |
| 口 | `GET /v1/admin/reaction-workflow`、`PUT` 同じ道 |
| 認証と認可 | リアクションの口の決まり |
| 副作用 | `PUT` だけ。設定を 1 つ書く |

要求 (`PUT`、知らない項目は断る): `enabled` (boolean、必須)。

応答: どちらも `200`。

| 項目 | 型 | 内容 |
|---|---|---|
| `enabled` | boolean | - |
| `readiness.status` | string | `disabled` / `ready` / `no_authorized_users` |
| `readiness.authorized_user_count` | integer | PR のマージを許された人の数 |
| `readiness.platforms` | object | `discord` と `slack` の `authorized_user_count` |
| `readiness.issues[]` | array | `discord_no_authorized_users` / `slack_no_authorized_users` |

エラー: 400 (本文)、500 `internal_error`。

| 受け入れケース | 期待 |
|---|---|
| 切る | 200 で `status: "disabled"` |
| 許された人が 0 人 | 200 で `status: "no_authorized_users"` |

テスト済み: `reactions_test.cpp`。

## reactions.mappings / reactions.set-mapping / reactions.remove-mapping

| 項目 | 内容 |
|---|---|
| 目的 | 絵文字と操作の割り当てを見る、上書きする、既定に戻す |
| 口 | `GET` / `PUT /v1/admin/reaction-mappings`、`DELETE /v1/admin/reaction-mappings/:emoji` |
| 認証と認可 | リアクションの口の決まり |
| 副作用 | `PUT` と `DELETE` だけ。上書きを 1 つ書く、消す |

要求 (`PUT`): `emoji` と `action` (`GET` の `actions[]` のどれか)。どちらも必須。

| 口 | 応答 (`200`) |
|---|---|
| `GET` | `defaults` と `overrides` (絵文字 → 操作名)、`actions[]` (操作名)、`action_help` (操作名 → `label` `summary` `mode`) |
| `PUT` `DELETE` | `overrides`。無い絵文字を消しても 200 |

| `error` | status | 条件 |
|---|---|---|
| `body.emoji (string) required` | 400 | 絵文字が無い |
| `body.emoji is reserved as non-actionable` | 400 | 👌 |
| `body.emoji is reserved for the knowledge flow` | 400 | 📚 |
| `powershell-run and its emoji are reserved` | 400 | 👈 🙏、または操作が `powershell-run` |
| `body.action must be one of …` | 400 | 知らない操作 |

| 受け入れケース | 期待 |
|---|---|
| 👌 に割り当てる | 400 |
| 上書きを消す | 200。既定の操作に戻る |

テスト済み: `reactions_test.cpp`。

## reactions.policies / reactions.set-policy

| 項目 | 内容 |
|---|---|
| 目的 | 操作ごとに、要る権限と、子会社で使えるかを見る、決める |
| 口 | `GET` / `PUT /v1/admin/reaction-action-policies` |
| 認証と認可 | リアクションの口の決まり |
| 副作用 | `PUT` だけ。上書きを 1 つ書く |

要求 (`PUT`): `action` (必須)、`subsidiary` (boolean か `null`)、`capability` (`none` / `session_spawn` / `merge_pr` / `kill_switch` / `session_end` か `null`)。`null` は既定に戻す。

応答 (`200`): `GET` は `actions[]` (`action` `help` `defaults` (`subsidiary` `capability`) `override` (無ければ `null`)) と `capabilities[]`。`PUT` は `overrides`。

エラー (400): `body.action must be one of …`、`body.action has a fixed policy` (`powershell-run` は変えられない)、`body.subsidiary must be boolean or null`、`body.capability must be …`。

| 受け入れケース | 期待 |
|---|---|
| `merge-pr` を子会社で使えなくする | 200、`overrides` に出る |
| `powershell-run` を変える | 400 |

テスト済み: `reactions_test.cpp`。

## reactions.skills / reactions.assign-skill / reactions.unassign-skill / reactions.install-presets / reactions.migrate-builtin

| 項目 | 内容 |
|---|---|
| 目的 | 絵文字にスキルを割り当てる。まとめて入れる、スキルの宣言から作る |
| 口 | `GET` / `PUT /v1/admin/reaction-skill-workflows`、`DELETE …/:emoji`、`POST …/presets`、`POST /v1/reaction-workflow/migrate-builtin` |
| 認証と認可 | リアクションの口の決まり |
| 副作用 | 書く口は、ワークスペースの `.claude/custom-reaction-workflows.json` を書き直す |

要求 (`PUT`、知らない項目は断る。`POST` 2 つは本文なし):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `emoji` | string | 必須 | 1〜32 字 |
| `skill` | string | 必須 | 1〜64 字。見つかったスキルの名前 |
| `mode` | string | 必須 | `inject` (動いているセッションに入れる) / `headless` (別に走らせる) |
| `args` / `model` / `cwd` / `action` / `label` | string | 任意 | 200 (1 行) / 64 / 400 / 64 / 80 字まで |

| 口 | 応答 (`200`) |
|---|---|
| `GET` | `path` `entries[]` `presets[]` (`available` 付き) `skills[]` (`name` `description` `source` `rwf`) `scanned_at` `notes[]` |
| `PUT` `DELETE` | `entries[]` |
| `POST …/presets` | `entries[]` と `missing_skills[]` |
| `POST …/migrate-builtin` | `path` `migrated` `entries[]` `uncovered[]` `added` `notes[]`。スキルをまだ調べていなければ、ここで手元のファイルを調べる |

エラー (400): 予約の絵文字 ([`reactions.mappings`](#reactionsmappings--reactionsset-mapping--reactionsremove-mapping) と同じ)、`unknown skill: …`、`body.action must be … for builtin emoji …`。500 `internal_error` (ファイルを書けない)。

| 受け入れケース | 期待 |
|---|---|
| 無いスキルを割り当てる | 400 |
| 同じ絵文字にもう 1 度割り当てる | 200。後の物に置き換わる |
| 足りないスキルがあるまとめ | 200。`missing_skills` に出る |

テスト済み: `reactions_test.cpp`。
