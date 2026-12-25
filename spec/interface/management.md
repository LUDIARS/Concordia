---
type: interface
title: "マネジメントとバグバウンティの API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# マネジメントとバグバウンティの API

一覧と共通の決まりは [README.md](README.md)。外のマネージャー AI (`dots`) に任せる任務と依頼、その出来事の記録、
自動ループの遮断器、バグの報告・仕分け・修正・企画を扱う。

## 共通

- 書く口は、マネジメントは `CONCORDIA_MANAGEMENT=1`、バグバウンティは `CONCORDIA_BOUNTY=1` のときだけ動く。切なら 503 `management_disabled` / `bounty_disabled`。DB が無ければ 503 `management_unavailable` / `bounty_unavailable`。
- **違う method と知らない下の道は 404** (405 でない)。
- マネジメントの error は `{"error": <code>, "message": <文>}`。項目の誤りは 400 `invalid_input` で、`message` にどの項目かが入る。本文が object でなければ 400 `invalid_body` (`detail` は無い)、query の誤りは 400 `invalid_query`。応答は `no-store`。
- バグバウンティの error は `{"error": <code>}`。報告する側の口では、断りに人が読む `reason` が付くことがある。
- どの口も操作の一覧に無く、`cli` と鍵では呼べない。`dots` 向けの 7 つは、専用の [MCP server](#mcp-の道具との対応) から呼ぶ。

## MCP の道具との対応

`concordia-management-mcp` は `dots` の PC で動く小さなプログラムで、標準入出力で MCP を話し、下の口を呼ぶ。道具 1 つが HTTP の口 1 つに当たる。

| 道具 | 引数 | 呼ぶ口 |
|---|---|---|
| `read_management_context` | なし | [`management.context`](#managementcontext--managementchanges) |
| `read_management_changes` | `after` (0 以上)、`limit` (1〜500)。どちらも任意 | [`management.changes`](#managementcontext--managementchanges) |
| `record_management_decision` | [`management.decide`](#managementdecide) の要求と同じ | [`management.decide`](#managementdecide) |
| `submit_management_request` | [`management.submit-request`](#managementsubmit-request) の要求と同じ | [`management.submit-request`](#managementsubmit-request) |
| `get_management_request` | `key` | [`management.get-request`](#managementget-request) |
| `evaluate_management_request` | `key` `action`、任意で `evidence_seqs` `note` | [`management.evaluate`](#managementevaluate) |
| `acknowledge_management_changes` | `seq` | [`management.acknowledge`](#managementacknowledge) |

| 項目 | 内容 |
|---|---|
| 運び方 | JSON-RPC 2.0。1 行に 1 通 |
| 設定 | `CONCORDIA_BASE_URL` (既定は手元の Cc)、`CONCORDIA_MANAGEMENT_TOKEN` (必須)、`CONCORDIA_MANAGEMENT_CF_CLIENT_ID` と `CONCORDIA_MANAGEMENT_CF_CLIENT_SECRET` (Cloudflare Access を通すとき。片方だけなら起動しない) |
| 期限 | 1 回 15 秒 |
| 2xx でない答え | `isError` の結果にして、status と Cc の本文を文で返す |
| 切断・期限切れ | `isError` で `{"error": "result_unknown"}`。書く道具は、同じ `decision_key` / `request_key` で送り直せば二重にならない |

テスト済み: `management_mcp_test.cpp`。

## 専用の入口

`dots` の PC から直接呼べるように、上の 7 つだけを出す別のポートを開ける。ほかの道は 404。

| 項目 | 内容 |
|---|---|
| 設定 | `CONCORDIA_MANAGEMENT_LISTEN=1`、`CONCORDIA_MANAGEMENT_LISTEN_PORT` (必須)、`CONCORDIA_MANAGEMENT_LISTEN_HOST` (`tailscale` なら tailnet のアドレスを探す)、`CONCORDIA_MANAGEMENT_PUBLIC_HOST` (公開するとき) |
| 認証と認可 | 任務のトークン ([`management.context`](#managementcontext--managementchanges))。公開ホスト宛ては、その前に Cloudflare Access の JWT (`cf-access-jwt-assertion`) の署名・発行元・宛先・期限を確かめる。だめなら 403 `access_required` |
| 大きさ | 本文 64 KiB。超えたら 413 `payload_too_large` |
| 回数 | 認証の失敗は、接続元ごとに 1 分 5 回まで。超えたら 429 `rate_limited` |
| 答えの期限 | 無い (共通の 30 秒は効かない)。糸は 2 本 |
| 開けないとき | 記録して、Cc の本体は動き続ける |

本体のポートの同じ口には、回数の決まりが無い。テスト済み: `management_remote_test.cpp`。

## management.missions

| 項目 | 内容 |
|---|---|
| 目的 | AI に任せている任務を見る |
| 口 | `GET /v1/admin/management/missions` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求: なし。応答: `200` で `missions[]` (新しい順)。トークンは返らない。

| 項目 | 型 | 内容 |
|---|---|---|
| `id` `name` `goal` | string | - |
| `department_id` | string \| null | 部署 |
| `project_codes[]` | array | 見てよいプロジェクト |
| `allowed_kinds[]` / `human_gate_kinds[]` | array | すぐ始めてよい依頼の種別 / 人の承認が要る種別 |
| `requires_effect_check` `allow_ai_only_evidence` `autonomous_evaluation` | boolean | 効果の確認が要る / AI の出来事だけを根拠にしてよい / AI が自分で成果を評価してよい |
| `max_open_requests` `daily_request_limit` `review_interval_minutes` | integer | 同時の依頼、1 日の依頼、見直しの間隔 |
| `status` | string | `active` / `stopped` |
| `created_at` `updated_at` `revision` | integer | 時刻は ms |

エラー: 共通だけ。

| 受け入れケース | 期待 |
|---|---|
| 任務が無い | 200 で `missions: []` |
| 旗が切 | 200 (読める) |

テスト済み: `management_test.cpp`。

## management.create-mission / management.update-mission

| 項目 | 内容 |
|---|---|
| 目的 | 任務を作る、変える |
| 口 | `POST /v1/admin/management/missions`、`PATCH …/missions/:id` |
| 認証と認可 | 管理 |
| 副作用 | 任務を 1 つ足す、書き換える。作ると、任務のトークンを 1 つ出す |

要求 (`PATCH` は変える項目だけ。知らない項目は無視する):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` / `goal` | string | 必須 | 1〜100 字 / 1〜4000 字 |
| `department_id` | string \| null | 任意 | 200 字まで。登録された部署 |
| `project_codes[]` | array | 必須 | 1 件以上。英数字で始まる 64 字まで |
| `allowed_kinds[]` / `human_gate_kinds[]` | array | `allowed_kinds` は必須 | 合わせて 1 件以上。英小文字で始まる 2〜41 字 (英小文字・数字・`_`・`-`) |
| `requires_effect_check` `allow_ai_only_evidence` `autonomous_evaluation` | boolean | 任意 | 既定 `false` |
| `max_open_requests` | integer | 任意 | 1〜20、既定 3 |
| `daily_request_limit` | integer | 任意 | 1〜200、既定 10 |
| `review_interval_minutes` | integer | 任意 | 5〜1440、既定 60 |

応答: 作ると `201` で `mission` と `token`。**`token` の平文はこの答えにしか無い。** 変えると `200` で `mission`。

エラー: 400 `invalid_input`、400 `department_not_found`、404 `not_found` (`PATCH`)。

状態: `POST` は送るたびに任務が増える。返事を失うとトークンも分からないので、[`management.missions`](#managementmissions) で見つけて [`management.rotate-token`](#managementstop-mission--managementresume-mission--managementrotate-token) で出し直す。`PATCH` は同じ値なら何度でもよい。

| 受け入れケース | 期待 |
|---|---|
| 種別が両方とも空 | 400 `invalid_input` |
| `project_codes` の重なり | 1 つにまとめて 201 |

テスト済み: `management_test.cpp`。

## management.stop-mission / management.resume-mission / management.rotate-token

| 項目 | 内容 |
|---|---|
| 目的 | 任務を止める、再開する、トークンを出し直す |
| 口 | `POST /v1/admin/management/missions/:id/stop`・`/resume`・`/token`。本文は要らない |
| 認証と認可 | 管理 |
| 副作用 | `stop` の後は、AI の判断と依頼を断る (読むことはできる)。始まっている依頼は止めない。`token` の前のトークンはすぐ使えなくなる |

要求: path の `id`。応答: `200` で `mission`。`token` は `mission` と新しい `token`。

エラー: 404 `not_found`。

状態: `stop` と `resume` は何度送っても同じ。`token` は送るたびに変わり、最後の物だけが使える。

| 受け入れケース | 期待 |
|---|---|
| 止めた任務のトークンで依頼する | 403 `mission_stopped` |
| 出し直した後に前のトークン | 401 `unauthorized` |

テスト済み: `management_test.cpp`。

## management.requests

| 項目 | 内容 |
|---|---|
| 目的 | AI が出した依頼と、人ができる操作を見る |
| 口 | `GET /v1/admin/management/requests` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求 (query): `mission_id` (任意)、`limit` (1〜500、既定 100)。

応答: `200` で `requests[]`。

| 項目 | 型 | 内容 |
|---|---|---|
| `id` `mission_id` `mission_name` `request_key` | string | `request_key` は AI が付けた鍵 |
| `kind` `project_code` `target_key` `purpose` `completion_criteria` `rationale` | string | - |
| `evidence_seqs[]` | array | 根拠の出来事の番号 |
| `state` | string | 下の表 |
| `attached_to` | string \| null | 先にある同じ対象の依頼 |
| `session_id` `spawn_id` `launch_deadline_at` | string / string / integer | まだなら `null` |
| `outcome_summary` `outcome_refs[]` `human_note` `error` | string / array / string / string | 無ければ `null` |
| `created_at` `updated_at` `revision` `delivered_revision` `discord_message_id` | integer / … / string \| null | Discord のカードの配達に使う |
| `actions[]` | array | 今できる操作 |

| `state` | 意味 |
|---|---|
| `waiting_human` / `rejected` | 人の承認待ち / 断った |
| `queued` `launching` `launch_unknown` `launch_failed` | 起動待ち / 起動中 / 起動したか不明 / 起動の失敗 |
| `attached` | 同じ対象の依頼があり、そちらに付けた |
| `dispatched` `execution_finished` `outcome_recorded` | 作業中 / 作業が終わった / 成果が記録された |
| `accepted` `effect_confirmed` `effect_not_met` | 成果を受け入れた / 効果があった / 効果が無かった |

エラー: 400 `invalid_query`。

| 受け入れケース | 期待 |
|---|---|
| 承認待ちの依頼 | `actions` に `approve` と `reject` |
| `limit=0` | 400 `invalid_query` |

テスト済み: `management_test.cpp`。

## management.request-action

| 項目 | 内容 |
|---|---|
| 目的 | 人が依頼を承認する、断る、成果を評価する |
| 口 | `POST /v1/admin/management/requests/:id/` の下の `approve` / `reject` / `accept` / `effect_confirmed` / `effect_not_met` |
| 認証と認可 | 管理 |
| 副作用 | 依頼の状態を進め、出来事を 1 つ記録する。`approve` の後は、2 秒ごとの見回りがランナーへ渡す |

要求: `actor` (決めた人、1〜200 字、必須)、`note` (4000 字まで、任意)。応答: `200` で `request`。

| 今の `state` | 操作 | 次 |
|---|---|---|
| `waiting_human` | `approve` / `reject` | `queued` / `rejected` |
| `execution_finished` `outcome_recorded` | `accept` | `accepted` |
| `accepted` (効果の確認が要る任務) | `effect_confirmed` / `effect_not_met` | 同じ名前 |

エラー: 404 `not_found` / `unknown_action`、409 `invalid_state` (上の表に無い)、409 `conflict` (同時に変わった)。

状態: 2 回目は 409 `invalid_state`。返事を失ったら [`management.requests`](#managementrequests) の `state` を見る。

| 受け入れケース | 期待 |
|---|---|
| 承認を 2 回押す | 200、次は 409。作業は 1 つだけ始まる |
| `actor` が無い | 400 |

テスト済み: `management_test.cpp`。

## management.deliveries / management.record-delivery

| 項目 | 内容 |
|---|---|
| 目的 | 依頼のカードを Discord に出す係が、出す物を取り、出した物を記録する。C++ 版は同じことを自分の中で行うので、呼ぶ相手は無い |
| 口 | `GET /v1/admin/management/deliveries`、`POST /v1/admin/management/requests/:id/delivery` |
| 認証と認可 | `GET` は閲覧、`POST` は管理 |
| 副作用 | どちらもあり。`GET` も、カードの要らない版を届いたと記録する。だから旗が切なら `GET` も 503 |

要求 (`POST`): `revision` (1 以上、必須)、`message_id` (Discord の ID、25 桁まで、任意)。

応答: `GET` は `200` で `deliveries[]` (20 件まで)。`POST` は `200` で `request`。

エラー: 400 `invalid_input`、404 `not_found`、503 `management_disabled`。

状態: 届いた版は前にだけ進む。古い版を送っても戻らないので、送り直してよい。

| 受け入れケース | 期待 |
|---|---|
| 版 2 の後に版 1 を記録する | 200 で `delivered_revision` は 2 のまま |
| 旗が切で `GET` | 503 |

テスト済み: `management_test.cpp`。

## management.ingest-event

| 項目 | 内容 |
|---|---|
| 目的 | ほかのサービスが、任務の AI に見せる出来事を記録する |
| 口 | `POST /v1/management/events` |
| 認証と認可 | **閲覧** |
| 副作用 | 出来事を 1 つ足す |

要求 (`content-type` は見ない):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `event_key` | string | 必須 | 英数字で始まる 200 字まで (英数字と `. _ : / # -`)。重なりを除く鍵 |
| `source` | string | 必須 | 英小文字で始まる 32 字まで。`cc` は使えない |
| `kind` / `project_code` | string | 必須 | [`management.create-mission`](#managementcreate-mission--managementupdate-mission) の種別 / コードと同じ形 |
| `target_key` | string \| null | 任意 | 対象。`event_key` と同じ文字。空文字は `null` とみなす |
| `origin` | string | 必須 | `human` / `ai` / `system` |
| `parent_request_id` | string \| null | 任意 | もとの依頼 |
| `summary` | string | 必須 | 2000 字まで |
| `ref_url` | string \| null | 任意 | 1000 字まで。空文字は `null` とみなす |
| `observed_at` | integer | 任意 | ms。省略なら今 |

応答: 新しければ `201`、同じ鍵で同じ中身なら `200`。`event` (要求の項目と `seq`、受け取った時刻) と `created` (boolean)。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_input` | 400 | 項目が合わない | 直す。送り直さない |
| `reserved_source` | 400 | `source` が `cc` | 自分の名前にする |
| `event_key_conflict` | 409 | 同じ鍵で中身が違う | 送り直さない。別の出来事なら鍵を変える |

状態: `event_key` が同じなら、何度送っても 1 件。返事を失ったら同じ物を送り直す。`ref_url`・`parent_request_id`・`observed_at` の違いは比べず、最初の値が残る。

| 受け入れケース | 期待 |
|---|---|
| 同じ物を 2 回送る | 201、次は 200 で `created: false` |
| 同じ鍵で `summary` を変える | 409 |

テスト済み: `management_test.cpp`。

## management.record-outcome

| 項目 | 内容 |
|---|---|
| 目的 | 依頼を受けた AI のセッションが、成果を記録する |
| 口 | `POST /v1/management/requests/:id/outcome` |
| 認証と認可 | **閲覧** に加えて、`session_id` がその依頼の担当と同じこと |
| 副作用 | 依頼を `outcome_recorded` にし、出来事を 1 つ記録する |

要求: `session_id` (必須)、`summary` (1〜2000 字、必須)、`refs[]` (20 件、1 件 500 字まで、任意)。応答: `200` で `request`。

エラー: 403 `not_assignee`、404 `not_found`、409 `invalid_state` (`dispatched` `execution_finished` `outcome_recorded` 以外)。

状態: 記録した後も、人が受け入れるまでは書き直せる。送り直してよい。

| 受け入れケース | 期待 |
|---|---|
| 担当でないセッション | 403 |
| 受け入れた後に書く | 409 |

テスト済み: `management_test.cpp`。

## 任務の AI の口に共通の決まり

| 項目 | 内容 |
|---|---|
| 認証と認可 | `authorization: Bearer <任務のトークン>`。無いか違えば 401 `unauthorized`。見える物は、その任務のプロジェクトの出来事と、その任務の依頼だけ。本体のポートでは、その前に入口も通る |
| 旗 | 読む口は旗が切でも答える。書く口は 503 `management_disabled` |
| 止まった任務 | 読める。判断と依頼は 403 `mission_stopped` |

## management.context / management.changes

| 項目 | 内容 |
|---|---|
| 目的 | AI が起きるたびに、任務・未処理の変更・依頼・枠をまとめて読む / 出来事を続きから読む |
| 口 | `GET /v1/management/context`、`GET /v1/management/changes` |
| 認証と認可 | 任務の AI の口の決まり |
| 副作用 | なし |

要求: `changes` は query の `after` (この番号より後。省略なら確認した番号) と `limit` (1〜500、既定 100)。

| `context` の項目 | 内容 |
|---|---|
| `mission` | [`management.missions`](#managementmissions) の 1 件 |
| `acknowledged_seq` / `pending_changes` | 確認した番号 / その後の出来事の数 |
| `requests[]` / `decisions[]` | 新しい順に、終わっていない依頼 50 件 (`rejected` `launch_failed` `effect_confirmed` `effect_not_met` を除く) / 判断 20 件 |
| `live_sessions[]` | C++ 版では常に空 |
| `sources[]` | `source` `last_observed_at` `last_received_at` `last_seq` |
| `limits` | `active_requests` `max_open_requests` `requests_today` `daily_request_limit` |

| `changes` の項目 | 内容 |
|---|---|
| `after` / `next_after` | 受け取った値 / 次に渡す値 |
| `events[]` | 出来事。番号の順 |
| `sources[]` | 上と同じ |

エラー: 401 `unauthorized`、400 `invalid_query` (`changes`)。

| 受け入れケース | 期待 |
|---|---|
| ほかのプロジェクトの出来事 | 出ない |
| `limit=501` | 400 |
| 続きが無い | 200 で `events: []` |

テスト済み: `management_test.cpp`、`management_remote_test.cpp`。

## management.decide

| 項目 | 内容 |
|---|---|
| 目的 | AI が「待つ・見送る・調べる・付ける」と決めたことを、根拠と一緒に残す |
| 口 | `POST /v1/management/decisions` |
| 認証と認可 | 任務の AI の口の決まり |
| 副作用 | 判断を 1 つ足す |

要求: `decision_key` (重なりを除く鍵)、`verdict` (`wait` / `skip` / `investigate` / `attach`)、`evidence_seqs[]` (1〜200 件の出来事の番号)、`rationale` (理由)。どれも必須。

応答: 新しければ `201`、同じ鍵で同じ中身なら `200`。`decision` と `created`。

エラー: 400 `invalid_input`、403 `mission_stopped`、409 `decision_key_conflict` (同じ鍵で中身が違う)、409 `evidence_not_visible` (見えない番号)。

状態: `decision_key` が同じなら何度送っても 1 件。

| 受け入れケース | 期待 |
|---|---|
| 同じ物を 2 回送る | 201、次は 200 |
| 範囲の外の出来事を根拠にする | 409 `evidence_not_visible` |

テスト済み: `management_test.cpp`。

## management.submit-request

| 項目 | 内容 |
|---|---|
| 目的 | AI が、1 つの作業を依頼する |
| 口 | `POST /v1/management/requests` |
| 認証と認可 | 任務の AI の口の決まり |
| 副作用 | 依頼を 1 つ足す。人の承認が要らなければ、2 秒ごとの見回りが組織のランナーの台帳へ渡す |

要求 (どれも必須): `request_key` (重なりを除く鍵) `kind` `project_code` `target_key` (空白は不可) `purpose` `completion_criteria` `evidence_seqs[]` (1〜200 件) `rationale`。

応答: 新しければ `201`、同じ鍵で同じ中身なら `200`。`request` ([`management.requests`](#managementrequests) の 1 件) と `created`。`state` は次のどれか。

| `state` | とき |
|---|---|
| `attached` | 同じ対象の依頼がもう動いている。`attached_to` がその依頼 |
| `waiting_human` | 人の承認が要る種別 |
| `queued` | すぐ始める |

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `mission_stopped` | 403 | 任務が止まっている | 人が再開するまで待つ |
| `request_key_conflict` | 409 | 同じ鍵で中身が違う | 別の依頼なら鍵を変える |
| `kind_not_allowed` / `project_out_of_scope` | 409 | 任務の範囲の外 | 依頼しない |
| `evidence_not_visible` / `evidence_ai_only` | 409 | 見えない根拠 / AI の出来事だけの根拠 | 人かシステムの根拠を付ける |
| `limit_open_requests` / `limit_daily` | 409 | 枠が無い | 依頼が終わるか、翌日を待つ |
| `circuit_breaker_open` | 409 | 遮断器が開いている | 人が閉じるまで待つ |

状態: `request_key` が同じなら何度送っても 1 件 (`rationale` の違いは比べない)。成果は [`management.get-request`](#managementget-request) で読む (人の承認が入るので、応答は待たない)。

| 受け入れケース | 期待 |
|---|---|
| 同じ物を 2 回送る | 201、次は 200。作業は 1 つ |
| 人の承認が要る種別 | 201 で `waiting_human` |
| 枠が埋まっている | 409 `limit_open_requests` |

テスト済み: `management_test.cpp`。

## management.get-request

| 項目 | 内容 |
|---|---|
| 目的 | 依頼の進みと成果を読む |
| 口 | `GET /v1/management/requests/:key` |
| 認証と認可 | 任務の AI の口の決まり |
| 副作用 | なし |

要求: path の `key` (`request_key` か、依頼の `id`)。応答: `200` で `request`。

エラー: 401 `unauthorized`、404 `not_found` (ほかの任務の依頼も 404)。

| 受け入れケース | 期待 |
|---|---|
| ほかの任務の `id` | 404 |
| 作業が終わった依頼 | `state` が `outcome_recorded` か `execution_finished` |

テスト済み: `management_test.cpp`。

## management.evaluate

| 項目 | 内容 |
|---|---|
| 目的 | 自分で評価してよい任務の AI が、成果を受け入れる、効果を確かめる |
| 口 | `POST /v1/management/requests/:key/evaluate` |
| 認証と認可 | 任務の AI の口の決まりと、任務の `autonomous_evaluation` |
| 副作用 | 依頼の状態を進める。`accept` は `outcome_recorded` からだけで、効果の 2 つは [`management.request-action`](#managementrequest-action) の表と同じ |

要求: `action` (`accept` / `effect_confirmed` / `effect_not_met`、必須)、`evidence_seqs[]` (効果の 2 つでは必須)、`note` (1000 字まで、任意)。応答: `200` で `request`。

エラー: 400 `invalid_action`、403 `autonomous_evaluation_forbidden` (許していない任務、AI だけで進めてはいけない依頼)、404 `not_found`、409 `invalid_state`、409 `evidence_not_visible`。

状態: 2 回目は 409 `invalid_state`。返事を失ったら [`management.get-request`](#managementget-request) で見る。

| 受け入れケース | 期待 |
|---|---|
| 許していない任務 | 403 |
| 根拠の無い `effect_confirmed` | 400 |

テスト済み: `management_test.cpp`。

## management.acknowledge

| 項目 | 内容 |
|---|---|
| 目的 | ここまでの出来事を全部見て、決めたと記録する |
| 口 | `POST /v1/management/acknowledge` |
| 認証と認可 | 任務の AI の口の決まり |
| 副作用 | 確認した番号を進める |

要求: `seq` (1 以上)。省略すると、今の番号のまま返す。応答: `200` で `acknowledged_seq`。

エラー: 400 `invalid_input`、409 `undecided_changes` (`seq` までに、判断にも依頼にも出てこない出来事がある。`message` に番号が入る。`origin` が `system` の物は決めなくてよい)。

状態: 番号は前にだけ進む。送り直してよい。最後の出来事より大きい番号も受け付け、その番号までの、これから届く出来事も確認済みになる。[`management.changes`](#managementcontext--managementchanges) の `next_after` より大きい値を送らない。

| 受け入れケース | 期待 |
|---|---|
| 決めていない出来事が残る | 409。番号は進まない |
| 全部決めた後 | 200 |

テスト済み: `management_test.cpp`。

## 遮断器に共通の決まり

自動のループが暴れたときに、新しい作業を断る仕組み。開いている間は、[`breaker.check`](#breakercheck) と [`management.submit-request`](#managementsubmit-request) が断る。

| 項目 | 内容 |
|---|---|
| 認証と認可 | 公開側でない loopback だけ。違えば 403 `local_only`。人が使う開閉と設定は **管理** |
| 大きさ | 本文 4096 バイト (413 `payload_too_large`) |
| 応答の `breaker` | `status` (`CLOSED` / `OPEN`) `config` `consecutive_failures` `opened_at` `reason` `target`。閉じていれば後の 3 つは `null` |
| `reason` | `manual` / `consecutive_failures` / `target_oscillation` / `concurrency_limit` / `trigger_rate_limit` |
| 開く条件 (既定) | 続けて 3 回失敗した。始めるときに、30 分のうちに同じ対象で 3 回目、終わっていない作業が 5 つある、5 分のうちに 10 回目 |
| 終わりの来ない作業 | [`breaker.failure`](#breakerfailure--breakersuccess) か [`breaker.success`](#breakerfailure--breakersuccess) が来るまで、時間が経っても、閉じ直しても「終わっていない」と数える |

## breaker.get

| 項目 | 内容 |
|---|---|
| 目的 | 遮断器の状態と設定を見る |
| 口 | `GET /v1/autonomous-loop/circuit-breaker` |
| 認証と認可 | 遮断器に共通の決まり |
| 副作用 | 冷却の時間を過ぎていれば、読んだときに閉じる。それ以外は無い |

要求: なし。応答: `200` で `breaker`。エラー: 403 `local_only`。状態: 何度読んでもよい。

| 受け入れケース | 期待 |
|---|---|
| 冷却を決めていない (既定) | 人が閉じるまで `OPEN` のまま |
| 冷却を過ぎた後に読む | `CLOSED` |

テスト済み: `management_test.cpp`。

## breaker.check

| 項目 | 内容 |
|---|---|
| 目的 | 自動の作業を始める前に、始めてよいかを聞き、始めたことを記録する |
| 口 | `POST /v1/autonomous-loop/circuit-breaker/check` |
| 認証と認可 | 遮断器に共通の決まり |
| 副作用 | `run_id` を付けたときだけ、開始を 1 つ記録する。条件に当たれば遮断器を開く |

要求は 2 つの形のどちらか。

- 聞くだけ: `{"source": "actio_sprint"}`。記録しない。旗が切でも答える。
- 始める: `run_id`・`project_code`・`target_key` (必須) と `session_id` (任意)。

応答: 始めてよければ `200` で `breaker`。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `circuit_breaker_open` | 409 | 開いている、または今開いた。`breaker` が付く | 始めない。人が閉じるのを待つ |
| `run_id_conflict` | 409 | 同じ `run_id` で中身が違う | 新しい `run_id` にする |
| `run_already_finished` | 409 | もう終わった `run_id` | 新しい `run_id` にする |

状態: 同じ `run_id` と同じ中身なら、送り直しても 1 回と数える。Actio は 5 秒で待つのをやめ、200 と 409 のほかは「聞けなかった」とみなす。

| 受け入れケース | 期待 |
|---|---|
| 同じ対象に 3 回始める | 409 で `reason: "target_oscillation"` |
| 旗が切で、聞くだけ | 200 |

テスト済み: `management_test.cpp`。

## breaker.failure / breaker.success

| 項目 | 内容 |
|---|---|
| 目的 | 始めた作業の終わりを知らせる |
| 口 | `POST /v1/autonomous-loop/circuit-breaker/failure`・`/success` |
| 認証と認可 | 遮断器に共通の決まり |
| 副作用 | その作業を終える。`failure` は続けての失敗を 1 増やし、上限に届けば開く。`success` は 0 に戻す |

要求: `run_id` (必須)、`session_id` (任意)。応答: `200` で `breaker`。

エラー: 404 `run_not_found`、409 `run_already_finished` (違う終わり方で 2 回目)。

状態: 同じ終わり方なら、送り直しても 1 回と数えて 200。返事を失ったら同じ物を送り直す。

| 受け入れケース | 期待 |
|---|---|
| 続けて 3 回 `failure` | 200 で `status: "OPEN"` |
| 知らない `run_id` | 404 |

テスト済み: `management_test.cpp`。

## breaker.trip / breaker.reset / breaker.configure

| 項目 | 内容 |
|---|---|
| 目的 | 人が遮断器を開く、閉じる、条件を変える |
| 口 | `POST …/trip`、`POST …/reset`、`PATCH …/config` |
| 認証と認可 | **管理** |
| 副作用 | 状態か設定を書く |

要求: `trip` は本文なしでよい。付けるなら対象 (`project_code` `target_key`、任意で `session_id`)。`reset` は本文を見ない。`configure` は変える項目だけで、知らない項目は断る。

| `configure` の項目 | 値域 | 既定 |
|---|---|---|
| `consecutive_failures` | 1〜1000 | 3 |
| `target_oscillation` | 1〜1000 | 3 |
| `concurrency_limit` | 1〜1000 | 5 |
| `trigger_rate_limit` | 1〜1000 | 10 |
| `cooldown_ms` | 1〜604800000 (7 日) か `null` | `null` (自動では閉じない) |

応答: `200` で `breaker`。エラー: 400 `invalid_config`、403 `local_only`、503 `management_disabled`。

状態: どれも同じ物を送り直して同じ結果になる。

| 受け入れケース | 期待 |
|---|---|
| 開けた後に [`breaker.check`](#breakercheck) | 409 で `reason: "manual"` |
| `concurrency_limit: 0` | 400 |

テスト済み: `management_test.cpp`。

## 報告する側に共通の決まり

報告する人を、本文で 1 つだけ示す。

| 誰 | 本文 | 認証と認可 |
|---|---|---|
| AI のセッション | `session_id` だけ | 閲覧 (この機械の loopback) に加えて、Nexus の観測で動いているセッション |
| 人 (Cocoiru から) | `platform: "cocoiru"` と `actor` (`user_id`、任意で `subsidiary_id`) | ヘッダー `x-concordia-bounty-operator` が、[`bounty.set-cocoiru-key`](#bountycocoiru-key--bountyset-cocoiru-key) で決めた鍵と同じ |
| 人 (Discord) | - | HTTP では断る (403)。Cc の中の bot が受ける |

| code | status | 条件 |
|---|---|---|
| `invalid_actor` | 400 | 両方書いた、どちらも無い、形が違う |
| `operator_unauthorized` | 403 | 鍵が違う、`platform: "discord"` |
| `invalid_session` | 403 | 動いていないセッションの報告 |
| `not_reporter` | 403 | 自分の報告でない |

## bounty.submit

| 項目 | 内容 |
|---|---|
| 目的 | バグを報告する |
| 口 | `POST /v1/bounty/reports` |
| 認証と認可 | 報告する側に共通の決まり |
| 副作用 | 報告を 1 件足す。120 秒ごとの見回りが、組織のランナーの AI に仕分けを頼む |

要求 (知らない項目は断る。報告する人のほかに):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `client_key` | string | 人は必須 | 1〜200 字。重なりを除く鍵。Cocoiru では利用者をまたいで 1 つなので、利用者ごとに違う値にする。セッションは省くと、本文から作る |
| `project` | string \| null | 任意 | 登録のコードか名前。分からなければ空 |
| `what_happened` / `repro_steps` | string | 任意 | 4000 字まで。`what_happened` が無ければ `needs_info` で受ける |
| `public_name` | string \| null | 任意 | 32 字まで。`@` `<` `>` `` ` ``、リンクは不可 |
| `event_id` | string \| null | 任意 | 企画 |
| `reply_to` | object | 任意 | 結果を返す先 (`guild_id` `channel_id` `notify_ref`) |

応答: 新しければ `201`、同じ `client_key` なら `200` (前の報告を返し、新しい本文は捨てる)。

| 項目 | 型 | 内容 |
|---|---|---|
| `report_id` `status` | string | `received` / `needs_info` (2 回目なら今の状態) |
| `project` | string \| null | 決まらなければ `null` |
| `missing[]` | array | 足りない項目。`what_happened` だけ |
| `reporter` / `has_recipient` | string / boolean | 出す名前 (無ければ「匿名」) / お礼を受ける人がいるか |
| `event` | object \| null | `id` と `title` |
| `created` / `message` | boolean / string | 新しいか / 人が読む文 |

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_report` / `text_too_long` | 400 | 本文が合わない | 直す |
| `client_key_required` | 400 | 人の報告に鍵が無い | 付ける |
| `unknown_project` / `unknown_company` / `public_name_invalid` / `event_not_applicable` | 400 | 登録に無い、使えない | 直す。プロジェクトは空でよい |
| `project_outside_company_scope` | 403 | 子会社に関係の無いプロジェクト | 空にする |

状態: 同じ `client_key` なら送り直しても 1 件。セッションが同じ本文を 2 回送っても 1 件。

| 受け入れケース | 期待 |
|---|---|
| 同じ鍵で違う本文 | 200 で前の報告。本文は変わらない |
| `what_happened` が無い | 201 で `needs_info` |
| 動いていないセッション | 403 |

テスト済み: `bounty_test.cpp`、`bounty_runtime_test.cpp`。

## bounty.amend / bounty.withdraw

| 項目 | 内容 |
|---|---|
| 目的 | 足りない情報を足す / 報告を取り下げる |
| 口 | `POST /v1/bounty/reports/:id/amend`、`POST …/withdraw` |
| 認証と認可 | 報告する側に共通の決まり。自分の報告だけ |
| 副作用 | `amend` は `needs_info` の報告の本文に書き足し、`received` に戻す。`withdraw` は `withdrawn` にする |

要求 (報告する人のほかに): `amend` は `what_happened` と `repro_steps` (前の分と合わせて 4000 字まで) のどちらか 1 つ以上。足した後も「何が起きたか」が空なら断る。

応答: `200` で [`bounty.submit`](#bountysubmit) と同じ形 (`created` と `message` は無い)。

エラー: 400 `invalid_amendment` / `amendment_empty` / `text_too_long`、404 `report_not_found`、409 `already_decided` (もう判定が出た)、409 `not_awaiting_info` (足せる状態でない)、409 `state_changed` (同時に変わった)。

状態: 取り下げた後と判定が出た後は変えられない (409)。返事を失ったら、送り直す前に、もう変わっていないかを人が [`bounty.report`](#bountyreports--bountyreport) で見る。

| 受け入れケース | 期待 |
|---|---|
| `needs_info` に足す | 200 で `received` |
| 判定の後に取り下げる | 409 `already_decided` |

テスト済み: `bounty_test.cpp`。

## bounty.appeal

| 項目 | 内容 |
|---|---|
| 目的 | 判定をもう 1 度見てもらう |
| 口 | `POST /v1/bounty/reports/:id/appeal` |
| 認証と認可 | 報告する側に共通の決まり。自分の報告だけ |
| 副作用 | 再審の願いを記録し、**答える前に** Discord の権限者のチャンネルへ 1 通送る |
| 答え方 | 単発。Discord の応答を待つ。1 回 20 秒までで、429 なら 5 秒まで待ってもう 1 回 (上限 45 秒) |

要求 (報告する人のほかに): `reason` (1〜1000 字、必須)。応答: `200` で `{"ok": true}`。Discord に送れなくても 200 (記録だけ残る)。

エラー: 400 `invalid_appeal` / `reason_required`、404 `report_not_found`、409 `not_appealable` (`rejected` `duplicate` `needs_info` でない)、409 `appeal_used`、409 `state_changed`。

状態: 1 件に 1 回だけ。先に記録してから送るので、返事を失っても送り直さない (409 `appeal_used` なら届いている)。

| 受け入れケース | 期待 |
|---|---|
| 2 回目 | 409 `appeal_used` |
| 採用された報告 | 409 `not_appealable` |

テスト済み: `bounty_test.cpp`。

## bounty.set-public-name

| 項目 | 内容 |
|---|---|
| 目的 | 報告する人の、外に出す名前を決める、消す |
| 口 | `POST /v1/bounty/reporters/public-name` |
| 認証と認可 | Cocoiru の鍵 (報告する側に共通の決まり) |
| 副作用 | 名前を 1 つ書く。前の報告の表示も変わる |

要求: `platform` (`cocoiru`。`discord` は 403)、`actor`、`public_name` (32 字までか、消すなら `null`)。どれも必須。

応答: `200` で `public_name` (string か `null`) と `display` (出る名前。無ければ「匿名」)。

エラー: 400 `invalid_public_name_request` / `invalid_actor` / `public_name_invalid` / `unknown_company`、403 `operator_unauthorized`。

状態: 何度書いても同じ。

| 受け入れケース | 期待 |
|---|---|
| `public_name: null` | 200 で `display: "匿名"` |
| `<` を含む名前 | 400 |

テスト済み: `bounty_test.cpp`。

## bounty.public-reports / bounty.public-projects

| 項目 | 内容 |
|---|---|
| 目的 | 公開してよいプロジェクトと、採用された報告を、Actio の公開の課題の画面に出す |
| 口 | `GET /v1/bounty/public-reports`、`GET /v1/projects/public-issues` |
| 認証と認可 | **入口** |
| 副作用 | なし。設定の旗が切でも読める |

要求: `public-reports` は query の `project` (コード。英字で始まる 32 字まで、必須)。

応答: `public-projects` は `200` で `projects[]` (`code` `project`)。`public-reports` は `200` で `project` と `reports[]` (200 件まで)。

| `reports[]` の項目 | 型 | 内容 |
|---|---|---|
| `report_id` `project` `title` | string | 公開用に書いた題。無ければ「(題名未設定)」。もとの本文は出ない |
| `summary` | string \| null | 公開用の要約。まだ無ければ `null` |
| `severity` / `status` | string \| null / string | `s1`〜`s4` か、決まっていなければ `null` / 採用の後の状態 |
| `reporter` | string | 外に出す名前か「匿名」 |
| `received_at` / `deployed_at` | integer / integer \| null | ms |
| `actio_source_ref` | string | Actio のタスクと結ぶ鍵 |

知られると危ない報告 (`sensitive`) は、直した物が出るまで載らない。登録に無い、または非公開のプロジェクトは、区別せずに空で返す。

エラー: 400 `invalid_project`。

| 受け入れケース | 期待 |
|---|---|
| 非公開のプロジェクト | 200 で `reports: []` |
| 危ない報告が直る前 | 載らない |

テスト済み: `bounty_test.cpp`。

## bounty.reports / bounty.report

| 項目 | 内容 |
|---|---|
| 目的 | 報告を絞って並べる / 1 件を全部見る |
| 口 | `GET /v1/bounty/reports`、`GET /v1/bounty/reports/:id` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求 (一覧の query、どれも任意): `status`、`project`、`company` (`hq` は本社)、`event` (`none` は企画なし)、`limit` (1〜100、既定 50)、`offset`。数は読めなければ既定、範囲の外は近い端に寄せる。

応答: 一覧は `200` で `reports[]` `total` `limit` `offset` `hotfix_daily_limit`。1 件は `200` で `report`。

| 項目 | 内容 |
|---|---|
| `id` `project` `company` `reporter` `recipient` `event_id` `public_title` | 決まっていなければ `null` |
| `status` | `received` / `needs_info` / `rejected` / `duplicate` / `accepted` / `fix_pending` / `fixing` / `fix_submitted` / `deployed` / `withdrawn` |
| `severity` / `verdict` | `s1`〜`s4` か `null` / `accepted` `duplicate` `rejected` `needs_info` か `null` |
| `actio_task_ref` `actio_task_error` `fix_pr` `received_at` `deployed_at` | 直しの進み。まだなら `null` |
| `needs_attention` | 人の手が要る理由の文か `null` |

1 件には次も入る: `what_happened` `repro_steps` `intake_platform` `verdict_reason` `sensitive` `self_inflicted` `hotfix_eligible` `duplicate_of` `public_summary` `deploy` `triage` `appeal` `hotfix` `events[]` (履歴)。

エラー: 400 `invalid_status` (`allowed` に使える値)、404 `report_not_found`。

| 受け入れケース | 期待 |
|---|---|
| `limit=999` | 200 で `limit: 100` |
| 公開側で組織の外 | 401 / 403 |

テスト済み: `bounty_test.cpp`。

## bounty.judge / bounty.decide-appeal / bounty.retry-task

| 項目 | 内容 |
|---|---|
| 目的 | 権限者が判定を変える / 再審に答える / 作れなかった Actio のタスクを作り直す |
| 口 | `POST /v1/admin/bounty/reports/:id/` の下の `judgement` / `appeal-decision` / `retry-task` |
| 版 | 契約の版 1 |
| 認証と認可 | 管理 |
| 副作用 | 判定を書く。採用にすると **Actio にタスクを作り**、条件に合えば修正をランナーの台帳に積む。`appeal-decision` は報告者に返信する |
| `waitMs` | 1000 (既定) |
| `timeoutMs` | 120000 (提案)。Actio の前の確かめと作成が最悪で約 60 秒、Discord の返信が最悪で 45 秒 |
| `retainMs` | 3600000 (既定)。結果は報告に残る |
| `durable` | `true`。採用したのにタスクが無い報告は、見回りが 10 分ごとに作り直す |
| `cancel` | `none` |
| 同時に進める数 | 1 件の報告に 1 つ。同時なら 409 `state_changed` |

| 口 | 要求 |
|---|---|
| `judgement` | `reason` (1〜1000 字、必須)。`verdict` (`accepted` / `duplicate` / `rejected` / `needs_info`)、`severity` (`s1`〜`s4` か `null`)、`self_inflicted` (boolean) のどれか 1 つ以上。`duplicate` なら `duplicate_of` |
| `appeal-decision` | `uphold` (boolean、必須)、`reason` (必須)。認めるなら `verdict` (`accepted` / `duplicate` / `rejected`) と `duplicate_of` |
| `retry-task` | なし |

```
bounty.judge
├─ record                          判定を書く (retry-task には無い)
├─ actio-task  after: record       採用のときだけ。Actio にタスクを作る
├─ hotfix      after: actio-task   条件に合うときだけ。修正を台帳に積む
└─ reply       after: hotfix       appeal-decision だけ。報告者に返信する
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `record` | - | 必須 | 新しい `status` | 下の表の code。何も残らない | 自分 (DB) | 上限なし |
| `actio-task` | `record` | 任意 | `actio_task_ref` | `actio_unavailable` は `retryable` で、見回りもやり直す。`no_binding` `team_ambiguous` `assignee_unresolved` `rejected` は設定を直してから `retry-task`。どれも `actio_task_error` に残る | Excubitor `GET /api/v1/services/actio`、Actio `POST /api/tasks` | 1 回 10 秒、全部で約 60 秒まで |
| `hotfix` | `actio-task` | 任意 | 走行の ID | 積めなければ `fix_pending` に戻り、権限者に知らせる | 自分 (ランナーの台帳) | 上限なし |
| `reply` | `hotfix` | 任意 | なし | 送れなくても判定は変わらない | Discord | 上限 45 秒 |

- 深さは 2、単位の最大は 5。兄弟は順に進み、`actio-task` が失敗しても `reply` は行う。
- 途中の結果は確定した物。`record` が済めば判定は変わっている。

今の応答: `200` で `{"ok": true}`。**Actio のタスクを作れなくても 200** で、結果は [`bounty.report`](#bountyreports--bountyreport) の `actio_task_error` に出る。`retry-task` は `created` (boolean) も返し、作れなければ `false`。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_judgement` / `invalid_appeal_decision` / `reason_required` | 400 | 本文が合わない | 直す |
| `nothing_changed` | 400 | 変える物が無い | 読み直す |
| `duplicate_target_invalid` | 400 | 重複の相手が無い、自分、別のプロジェクト | 相手を選び直す |
| `report_not_found` | 404 | 報告が無い | - |
| `transition_not_allowed` | 409 | 今の状態から移れない、プロジェクトが決まっていない採用 | 読み直す |
| `no_pending_appeal` | 409 | 再審の願いが無い、もう答えた | - |
| `not_accepted` / `task_exists` | 409 | `retry-task` の相手でない | - |
| `state_changed` | 409 | 同時に変わった | 読み直して決める |

| 状態 | 送り直すと |
|---|---|
| 同じ判定がもう書かれている | 400 `nothing_changed`。二重にならない |
| 採用済みで、タスクが無い | 見回りか `retry-task` が作る。Actio は報告の ID で重なりを除く |
| タスクがある | `retry-task` は 409 `task_exists` |

| 受け入れケース | 期待 |
|---|---|
| 却下にする | 規定時間内に `ok`。`actio-task` は動かない |
| 採用にし、Actio の答えが遅い | `pending` の後、`actio-task` が済んで `ok` |
| 採用にし、Actio が止まっている | 判定は `accepted`。`actio-task` だけ失敗し、10 分ごとにやり直す |
| 同じ採用を 2 回押す | 2 回目は 400 `nothing_changed`。タスクは 1 つ |

テスト済み: `bounty_test.cpp`。

## bounty.close

| 項目 | 内容 |
|---|---|
| 目的 | 配備の知らせが来ない報告を、証拠を付けて手で閉じる |
| 口 | `POST /v1/admin/bounty/reports/:id/close` |
| 認証と認可 | 管理 |
| 副作用 | `deployed` にし、**答える前に** 報告者へ Discord で返信する。返信できたかは履歴に残る |
| 答え方 | 単発。Discord の応答を待つ (上限 45 秒) |

要求: `evidence` (1〜1000 字、必須)。応答: `200` で `{"ok": true}`。返信できなくても 200。

エラー: 400 `invalid_close` / `evidence_required`、404 `report_not_found`、409 `not_closable` (直しが進んでいない)、409 `state_changed`。

状態: 閉じた後は 409 `not_closable`。返事を失ったら [`bounty.report`](#bountyreports--bountyreport) の `status` を見る。

| 受け入れケース | 期待 |
|---|---|
| 仕分け待ちの報告 | 409 `not_closable` |
| 2 回押す | 200、次は 409。返信は 1 通 |

テスト済み: `bounty_test.cpp`。

## bounty.cocoiru-key / bounty.set-cocoiru-key

| 項目 | 内容 |
|---|---|
| 目的 | Cocoiru が人の名前で報告するための鍵を、決める、消す、あるかを見る |
| 口 | `GET` / `PUT /v1/admin/bounty/cocoiru-key` |
| 認証と認可 | `GET` は閲覧、`PUT` は管理 |
| 副作用 | `PUT` だけ。鍵を暗号にして置く。前の鍵はすぐ使えなくなる |

要求 (`PUT`): `key` (16〜500 字か、消すなら `null`、必須)。

応答: どちらも `200` で `configured` (boolean)。鍵の値は返らない。

エラー: 400 `invalid_cocoiru_key` / `cocoiru_key_too_short`、503 `secret_box_unavailable` (暗号の鍵が無い)。状態: 同じ鍵を何度書いてもよい。

| 受け入れケース | 期待 |
|---|---|
| 15 字の鍵 | 400 `cocoiru_key_too_short` |
| 消した後の Cocoiru の報告 | 403 `operator_unauthorized` |

テスト済み: `bounty_test.cpp`、`bounty_runtime_test.cpp`。

## bounty.events

| 項目 | 内容 |
|---|---|
| 目的 | バグバウンティの企画を見る |
| 口 | `GET /v1/bounty/events` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求: なし。応答: `200` で `events[]`。

`id` `title` `starts_at` `ends_at` (ms) `projects[]` `channels[]` (`discord` / `session` / `cocoiru`) `guidance` `ended_early_at` `ended_by` (早く終えていなければ `null`) `created_by` `created_at` `updated_at` `phase` (`scheduled` / `open` / `ended`)。

エラー: 共通だけ。

| 受け入れケース | 期待 |
|---|---|
| 始まる前の企画 | `phase: "scheduled"` |
| 早く終えた企画 | `phase: "ended"`、`ended_early_at` が入る |

テスト済み: `bounty_test.cpp`。

## bounty.create-event / bounty.update-event / bounty.end-event

| 項目 | 内容 |
|---|---|
| 目的 | 企画を作る、変える、早く終える |
| 口 | `POST /v1/admin/bounty/events`、`PATCH …/events/:id`、`POST …/events/:id/end` |
| 認証と認可 | 管理 |
| 副作用 | 企画を 1 つ書く。開いている間の報告に企画が付く |

要求 (`PATCH` は変える項目だけ、`end` は本文なし、知らない項目は断る):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `title` | string | 必須 | 1〜100 字、1 行。`` ` `` は不可 |
| `starts_at` / `ends_at` | integer | 必須 | ms。終わりが後 |
| `projects[]` | array | 必須 | 50 件まで。登録のコード |
| `channels[]` | array | 必須 | `discord` / `session` / `cocoiru` |
| `guidance` | string | 任意 | 1000 字まで、1 行。`` ` `` は不可 |

応答: 作ると `201`、ほかは `200` で `event` ([`bounty.events`](#bountyevents) の 1 件)。

| code | status | 条件 |
|---|---|---|
| `invalid_event` `title_invalid` `guidance_invalid` `period_invalid` `projects_invalid` `channels_invalid` `unknown_project` | 400 | 項目が合わない |
| `event_not_found` | 404 | 企画が無い |
| `event_started` / `event_projects_reduced` | 409 | 始まった企画の開始の時刻を変えた / プロジェクトを減らした |
| `event_ended` / `state_changed` | 409 | もう終わった / 同時に変わった |

状態: `POST` は送るたびに企画が増える。返事を失ったら [`bounty.events`](#bountyevents) で見てから決める。`end` の 2 回目は 409 `event_ended`。

| 受け入れケース | 期待 |
|---|---|
| 始まった企画のプロジェクトを足す | 200 |
| 始まった企画のプロジェクトを減らす | 409 `event_projects_reduced` |

テスト済み: `bounty_test.cpp`。
