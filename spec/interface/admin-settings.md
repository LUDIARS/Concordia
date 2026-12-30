---
type: interface
title: "設定と接続の API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# 設定と接続の API

一覧と共通の決まりは [README.md](README.md)。

## 共通

この領域だけの決まりで、各節には違う所だけを書く。

| 項目 | 決まり |
|---|---|
| 認証 | 特に書かなければ、GET / HEAD は **閲覧**、それ以外は **管理** |
| 道と method | 知らない道も、合わない method も 404 `not_found` (405 を返すのは `clients.*` と `interfaces.self` だけ) |
| 本文の上限 | 口ごとの上限を超えた本文と、壊れた JSON は、413 ではなく「本文が無い」のと同じ 400 になる。1 MiB を超えると共通の 413 |
| 秘密の値 | 応答には「設定してあるか」だけを出す。平文が出るのは、Cc が作った直後の 1 回だけ (`github.webhook-secret-set`、`line.push-token-issue`、`clients.create`) |
| 書いた物の置き場所 | DB (`CONCORDIA_DB_PATH`) に暗号化して書く |
| 500 | `internal_error`。DB の誤りと、保存した値を復号できないとき。中身はログにだけ残す |

書く口を開ける旗と、足りないときの 503 は次のとおり。旗は起動のときに読む。

| 口 | 旗 | 旗が切 | 部品が無い |
|---|---|---|---|
| `settings.*`、`discord.*`、`slack.*`、`github.*`、`revisor.*` | `CONCORDIA_ADMIN_SETTINGS=1` (読むだけなら要らない) | `admin_settings_disabled` | DB が無いと `admin_settings_unavailable` |
| `line.*` | `CONCORDIA_LINE_WEBHOOK=1` (読む口も) | `line_webhook_unavailable` | 同じ |
| `chat-relay.*` | `CONCORDIA_DISCORD_CHAT_RELAY=1` (読む口も) | `discord_chat_relay_unavailable` | 同じ |
| `budget.*` | `CONCORDIA_AI=1` (読むだけなら要らない) | `ai_disabled` | DB が無いと `ai_budget_unavailable` |
| `clients.*` | `CONCORDIA_INTERFACES=1` (読むだけなら要らない) | `interfaces_disabled` | DB が無いと `interfaces_unavailable` |

特に書かない書く口は、全部を書くか何も書かないかのどちらかで、同じ要求を送り直しても結果は同じである。
結果が不明なら、同じ領域の読む口で確かめて送り直す。

## 補足

`/v1/admin/cron-jobs` は別の領域 (定時ジョブ) が持つ。DB が無いときだけこの領域の口が受けるが、`admin_settings_unavailable` を返す。

## settings.list

| 項目 | 内容 |
|---|---|
| 目的 | 設定の画面と AI が、全項目の今の値と、その値がどこから来たかを読む |
| 口 | `GET /v1/admin/settings` |
| 認証と認可 | **閲覧** |
| 副作用 | なし |

要求は無い。応答は 200 で `sections` の配列。項目の無い section は出さない。

| 項目 | 型 | 内容 |
|---|---|---|
| `sections[].id` | 文字列 | `core`、`workspace`、`llm`、`discord`、`slack`、`session`、`compaction`、`delegation`、`harness`、`workflow`、`services`、`observability`、`logging`、`cache`、`pr-queue`、`deploy-notify`、`playtest-notify`、`github`、`federation`、`management`、`runtime` |
| `sections[].label`、`.description` | 文字列 | 画面に出す名前と説明 |
| `sections[].settings[]` | 配列 | 1 項目ずつ。下の表 |

| `settings[]` の項目 | 型 | 内容 |
|---|---|---|
| `key`、`section`、`label`、`description` | 文字列 | `key` は変わらない名前。書くときに使う |
| `kind` | 文字列 | `boolean`、`integer`、`string`、`string-list`、`enum`、`secret`、`json` |
| `envName`、`dbKey` | 文字列か null | 値の置き場所。無ければ null |
| `defaultValue` | 任意 | 既定値。無ければ null |
| `editable` | 真偽 | false なら `settings.set` では変えられない |
| `value` | 任意 | 今の値。`secret` はいつも null。保存した値を解釈できない整数も null |
| `set` | 真偽 | `secret` だけにある。値があるか |
| `source` | 文字列 | `db`、`env`、`default`、`none`。優先はこの順 |
| `enumValues`、`minValue`、`maxValue`、`stringPattern`、`stringPatternDescription`、`listEnvFormat`、`dbStore`、`managedBy` | - | 当てはまる項目にだけある。`listEnvFormat` は `semicolon` か `comma-or-newline`、`dbStore` は `meta`、`discord`、`slack`、`revisor`、`github` |
| `storedValue`、`effectiveNote` | 任意、文字列 | 止めてある機能だけにある。`value` は false に固定され、保存した値と理由がここに入る |

エラーは共通のとおり。

| 入力・状況 | 期待結果 |
|---|---|
| env・DB・壊れた値 | 優先の順に解決する。テスト済み: `settings_test.cpp` |
| 公開側から、管理者でない要求 | 403 `loopback_only`。テスト済み: `settings_test.cpp` |

## settings.set

| 項目 | 内容 |
|---|---|
| 目的 | 人が、1 つ以上の設定をまとめて変える |
| 口 | `PUT /v1/admin/settings` |
| 認証と認可 | **管理** |
| 副作用 | 設定の表を 1 つのトランザクションで書く |
| 大きさ | 256 KiB |

要求は `updates` (必須。1 件以上の `{key: 値}`)。値の形は項目の `kind` で決まる。

| `kind` | 値 |
|---|---|
| `boolean` | 真偽 |
| `integer` | 整数。`minValue`〜`maxValue` |
| `enum` | `enumValues` のどれか |
| `string`、`secret` | 文字列。前後の空白を落とす。空か null なら保存した値を消し、env か既定へ戻す |
| `string-list` | 文字列の配列。空の要素は落とす |
| `json` | 変えられない (`not_editable`) |

応答は 200 で `ok:true` と、書いた後の `sections` (`settings.list` と同じ形)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | `updates` が無い、空、object でない | 直して送る |
| `rejected` | 400 | 1 件でも受けられない。**何も書かない**。`rejected` に `{code, key, managedBy?, detail?}` の配列 | 理由の項目を直して全部を送り直す |
| `persistence_failed` | 503 | DB に書けなかった | `settings.list` で確かめて送り直す |

`rejected[].code` は `unknown_key`、`not_editable`、`invalid_value`、`backend_unavailable` (暗号の鍵が無く、保存できない)。

状態: 同じ `updates` を送り直しても結果は同じ。別の人が間に変えた値は上書きする (版の確かめは無い)。
起動のときに読む項目は、書いてもプロセスを起動し直すまで効かない。

| 入力・状況 | 期待結果 |
|---|---|
| 2 件のうち 1 件が知らない `key` | 400 `rejected` が 1 件。もう 1 件も書かれない。テスト済み: `settings_test.cpp` |
| 秘密の値を書く | 200。応答に値は出ない。テスト済み: `settings_test.cpp` |

## settings.state

| 項目 | 内容 |
|---|---|
| 目的 | 画面と AI が、運転の設定のまとめを 1 回で読む |
| 口 | `GET /v1/admin/state` |
| 認証と認可 | **閲覧** |
| 副作用 | なし |

要求は無い。応答は 200 で、次の項目をいつも全部返す。

| 項目 | 型 | 内容 |
|---|---|---|
| `chat_muted`、`rules_enabled`、`reaction_workflow_enabled`、`cc_workflow_enabled`、`revisor_auto_submit_enabled` | 真偽 | 運転の切り替え |
| `workspace_root`、`workspace_roots` | 文字列、文字列の配列 | 前者は後者の先頭。無ければ空の文字列 |
| `github_org` | 文字列 | 無ければ空の文字列 |
| `lictor_mode` | 文字列 | `dev`、`prod`、`auto` |
| `lictor_dev_path`、`lictor_prod_exe` | 文字列 | 無ければ空の文字列 |
| `daily_token_budget`、`delegation_max_concurrency` | 整数 | 0 以上 |
| `harness_strong_impl_models`、`harness_main_push_allowlist` | 文字列の配列 | - |
| `mention_user_id` | 文字列か null | 決めていなければ null |
| `cron_job_overrides` | object | `{ジョブ: 呼び名}` |
| `delegation_watchdog_enabled` | 真偽 | - |
| `delegation_watchdog_idle_sec`、`_max_nudges`、`_unstarted_sec` | 整数 | 1 以上 |
| `reaper_session_end_grace_sec` | 数か null | env の値が数でなければ null |
| `delegation_finished_run_scan_enabled`、`_auto_reap` | 真偽 | - |
| `delegation_finished_run_grace_sec` | 整数 | 1 以上 |
| `workflows` | object | `settings.workflows` の `workflows` と同じ |

セッションの起動や委託の値は C++ 版の動きには使わない。同じ DB を使う TS 版と画面のために読み書きだけする。

エラーは共通のとおり。受け入れケース: まとめの形は TS 版と同じ。テスト済み: `settings_test.cpp`。

## settings.value

運転の設定を 1 つずつ読み書きする口。`settings.value` が GET、`settings.value-set` が PUT。

| 項目 | 内容 |
|---|---|
| 目的 | 画面の切り替えが、1 つの設定だけを読み書きする |
| 認証と認可 | GET は **閲覧**、PUT は **管理** |
| 副作用 | GET はなし。PUT は設定を 1 つ書く |
| 大きさ | 256 KiB |

PUT の応答は GET と同じ形で、書いた後の値を返す。知らない欄は無視する。

| `/v1/admin/` の下 | 本文 (PUT) と応答 | 値域と注意 |
|---|---|---|
| `chat-mute` | `muted:真偽` | - |
| `rules-enabled`、`cc-workflow`、`revisor-auto-submit` | `enabled:真偽` | - |
| `delegation-watchdog` | `enabled:真偽, idle_sec, max_nudges, unstarted_sec:整数` | PUT ではどれも任意。数は正。小数は切り捨てる。1 つでも合わなければ全部書かない |
| `workspace-root` | `workspace_root:文字列` | **書くと `workspace-roots` の全部がこの 1 件に置き換わる** |
| `workspace-roots` | `workspace_roots:文字列の配列` | 空と重なりは落とす。空の配列なら env の値へ戻る |
| `github-org` | `github_org:文字列` | 前後の空白を落とす。空なら env か既定へ戻る |
| `harness-strong-impl-models` (PUT だけ) | `models:文字列の配列` | 空なら既定へ戻る |
| `mention-user-id` (PUT だけ) | `user_id:文字列か null` | null か空なら消す |

本文が合わないときの 400 は `invalid_body` ではなく、`error` に文が入る (例: `body.muted (boolean) required`、`idle_sec must be a number`)。
決まった語は `models_must_be_string_array` と `invalid_user_id` だけである。GET の無い 2 つを読むには `settings.state` を使う。

| 入力・状況 | 期待結果 |
|---|---|
| `delegation-watchdog` に `{"enabled":false,"idle_sec":0}` | 400。`enabled` も変わらない。テスト済み: `settings_test.cpp` |
| `workspace-roots` に空の配列 | 200 で env の値。テスト済み: `settings_test.cpp` |

## settings.workflows

| 項目 | 内容 |
|---|---|
| 目的 | ワークフローごとの切り替えと、その出所を読み、1 つを変える |
| 口 | `GET /v1/admin/workflows`、`PUT /v1/admin/workflows/:key` |
| 認証と認可 | GET は **閲覧**、PUT は **管理** |
| 副作用 | PUT は 1 つの切り替えを書く |

`:key` は `task`、`test`、`reaction`、`review`、`daily`、`morning`、`cost`、`director`、`curiosity`、`inbox`、`github`、`daily_goal`。
PUT の本文は `enabled:真偽` (必須)。

応答: GET は `workflows:{<key>: {enabled:真偽, source:"db" か "env" か "default"}}`。PUT は `{workflow:<key>, enabled, source}`。
既定は `github` だけ切、ほかは入。

| `error` | status | 条件 |
|---|---|---|
| `unknown workflow: <key> (valid: …)` | 404 | 知らない `:key` |
| `body.enabled (boolean) required` | 400 | `enabled` が無い、真偽でない |

受け入れケース: `github` に `true` → `{"workflow":"github","enabled":true,"source":"db"}`、知らない名前 → 404。テスト済み: `settings_test.cpp`。

## discord.config と slack.config

| 項目 | 内容 |
|---|---|
| 目的 | Bot の接続の設定と、常駐の接続の様子を読み書きする |
| 口 | `GET, PUT /v1/admin/discord/config`、`GET, PUT /v1/admin/slack/config` |
| 認証と認可 | GET は **閲覧**、PUT は **管理** |
| 副作用 | PUT は接続の設定を書く。**動いている接続には反映しない** |
| 大きさ | 256 KiB |

要求 (PUT)。どれも任意で、省いた欄は変えない。文字列は null か空で消す。知らない欄は無視する。

| 相手 | 項目 | 型 | 値域 |
|---|---|---|---|
| Discord | `enabled`、`permission_requests_enabled`、`message_optimization_enabled` | 真偽 | - |
| Discord | `guild_id`、`application_id` | 文字列か null | 64 文字まで |
| Discord | `token` | 文字列か null | 256 文字まで |
| Slack | `enabled` | 真偽 | - |
| Slack | `channel_id` | 文字列か null | 64 文字まで |
| Slack | `bot_token`、`app_token` | 文字列か null | 256 文字まで |

応答: GET は次の形。PUT は `ok:true`、`status` (GET と同じ形)、`restart:{ok:true, status:"process_restart_required"}`。

| 項目 | 型 | 内容 |
|---|---|---|
| 上の表の、鍵でない項目 | 真偽、文字列か null | 今の値。設定が無い文字列は null |
| `token_set` (Discord)、`bot_token_set`、`app_token_set` (Slack) | 真偽 | 鍵があるか |
| `source` | object | 項目ごとに `db`、`env`、`default`、`none`。鍵は `token`、`bot_token`、`app_token` の名前で入る |
| `runtime.running` | 真偽 | 接続を持っているか |
| `runtime.embedded_enabled` | 真偽 | この構成で接続を使うか |
| `runtime.last_status`、`runtime.last_error` | 文字列、文字列か null | 最後の操作の結果 (下の節の `status`)。まだ無ければ `not_started` と null |

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| 検査の文 | 400 | 本文の形が合わない。`invalid_body` ではない | 直して送る |
| `discord_admin_not_ready`、`slack_admin_not_ready` | 503 | 接続の操作の部品が無い (今の組み立てでは起きない)。`ok:false` も付く | - |

状態: 同じ本文を送り直しても結果は同じ。接続の値は起動のときに読むので、効かせるにはプロセスを起動し直す。`restart` の口では古い値で繋ぎ直す。

| 入力・状況 | 期待結果 |
|---|---|
| `bot_token` を書く | 200。`bot_token_set` が true で、値は出ない。テスト済み: `bot_config_test.cpp` |
| 旗が切 | 503 `admin_settings_disabled`。テスト済み: `bot_config_test.cpp` |

## discord.start と slack.start

`discord.start`、`.stop`、`.restart` と `slack.start`、`.stop`、`.restart` は同じ形である。

| 項目 | 内容 |
|---|---|
| 目的 | 常駐の接続 (Discord の Gateway、Slack の Socket Mode) を始める・止める・繋ぎ直す |
| 口 | `POST /v1/admin/{discord, slack}/{start, stop, restart}` |
| 認証と認可 | **管理**。`CONCORDIA_ADMIN_SETTINGS` の旗は要らない |
| 副作用 | 接続が変わる。設定は書かない。止めた状態は残らず、プロセスを起動し直すとまた繋ぐ |
| 同時に進める数 | 相手ごとに 1 つずつ。作業の列で答える。`stop` と `restart` は接続の糸が終わるのを待つ (上限を持たない) |

要求の本文は読まない。応答は `{ok, status, error?}`。

| `status` | HTTP | 意味 |
|---|---|---|
| `started`、`stopped`、`restarted` | 200 | 変わった。`started` は「繋ぎ始めた」で、繋がったかどうかは分からない |
| `already_running`、`already_stopped` | 200 | 変わらない |
| `disabled` | 200 | この構成では接続を使わない |
| `error` | 500 | 始められなかった。`error` に理由の文 |

503 の `*_admin_not_ready` は上の節と同じ。状態: 送り直してよい。`restart` は送り直すたびに切れる。
結果が不明なら `discord.config` / `slack.config` の `runtime` で確かめる。

| 入力・状況 | 期待結果 |
|---|---|
| 使わない構成で `start` | 200 `disabled`。テスト済み: `bot_config_test.cpp` |
| 動いているときに `start` を 2 回 | 2 回目は `already_running`。テスト済み: `bot_config_test.cpp` |

## slack.member-map と slack.always-invite

| 項目 | 内容 |
|---|---|
| 目的 | Discord の人と Slack の人の対応表と、作ったチャンネルにいつも招く人を読み書きする |
| 口 | `GET, PUT /v1/admin/slack/member-map`、`GET, PUT /v1/admin/slack/always-invite` |
| 認証と認可 | GET は **閲覧**、PUT は **管理** |
| 副作用 | PUT は一覧の**全部を置き換える** (1 件ずつ足す口は無い) |
| 大きさ | 256 KiB |

| 口 | 本文 (PUT) と応答 | 値域 |
|---|---|---|
| `member-map` | `entries:{discord_user_id:文字列, slack_user_id:文字列}[]` | 500 件まで。Discord は数字 5〜32 桁、Slack は `U` か `W` で始まる 3〜32 文字の英大文字と数字。同じ Discord の ID は後の値が勝つ |
| `always-invite` | `user_ids:文字列[]` | 50 件まで。Slack の ID。重なりは落とす |

PUT の必須の欄はどちらも 1 つで、知らない欄は断る。応答は PUT も GET も、整えた後の一覧。保存した値が壊れていれば空の配列を返す。

| `error` | status | 条件 |
|---|---|---|
| 検査の文、`invalid Discord user id: …`、`invalid Slack user id: …` | 400 | 形か ID が合わない。何も書かない |

受け入れケース: 形の違う ID を含む一覧 → 400 で、前の一覧のまま。テスト済み: `bot_config_test.cpp`。

## github.status

| 項目 | 内容 |
|---|---|
| 目的 | GitHub の Issue から作業を始める仕組みの設定と、対象のプロジェクト、見かけた人の名簿を読む |
| 口 | `GET /v1/admin/github` |
| 認証と認可 | **閲覧** |
| 副作用 | なし |

| 応答の項目 | 型 | 内容 |
|---|---|---|
| `webhook_secret_set` | 真偽 | 共通の secret があるか |
| `webhook_secret_error` | 文字列か null | 保存した secret を復号できないときの文 |
| `label`、`base_branch`、`fix_call_name` | 文字列 | - |
| `trusted_actors` | 文字列の配列 | 信頼する login (小文字) |
| `poll_interval_min` | 整数 | 分。1〜1440 |
| `projects[]` | `{code, project, repo_origin:文字列か null, webhook_secret_set:真偽}` | この仕組みを使うと決めたプロジェクトだけ |
| `actors[]` | `{login, display_login, last_kind, last_repo, last_issue_number:整数, seen_count:整数, first_seen_at:整数, last_seen_at:整数, trusted:真偽}` | 新しい順に 100 件まで。表が無ければ空 |

エラーは共通のとおり。受け入れケース: 作った secret の値は応答に出ない。テスト済み: `bot_config_test.cpp`。

## github.webhook-secret-set

`github.webhook-secret-set` が PUT、`github.webhook-secret-clear` が DELETE。

| 項目 | 内容 |
|---|---|
| 目的 | GitHub の webhook の署名を確かめる secret を、共通かリポジトリ別に決める・消す |
| 口 | `PUT, DELETE /v1/admin/github/webhook-secret` |
| 認証と認可 | **管理** |
| 副作用 | secret を置き換える・消す。GitHub の側を直すまで、その webhook は通らない |
| 大きさ | 64 KiB |

PUT の本文。知らない欄は断る。DELETE は問い合わせの `repo` (任意) だけを読む。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `secret` | 文字列 | 任意 | 16〜200 文字。省くと Cc が作る |
| `repo` | 文字列 | 任意 | 3〜200 文字。`owner/name` に直せる物。省くと共通の secret |

応答: PUT は `ok:true` と `secret`。`secret` は Cc が作ったときだけ平文 (32 文字) で、渡したときは null。DELETE は `ok:true` (無くても同じ)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | 長さや形が合わない | 直して送る |
| `invalid_repo` | 400 | `repo` を `owner/name` に直せない | 直して送る |
| `secret_store_unavailable` | 503 | 保存できない (鍵が無い、DB の誤り) | Cc の secret-box の設定を確かめる |

状態: `secret` を渡した PUT と DELETE は送り直してよい。**`secret` を省いた PUT は、送り直すたびに新しい secret に替わる。**
応答を失ったら平文は二度と読めないので、作り直して GitHub に貼る。壊れた JSON と 64 KiB 超の PUT は 400 `invalid_body` で断る。

| 入力・状況 | 期待結果 |
|---|---|
| 本文なしの PUT | 200。`secret` は 32 文字。テスト済み: `bot_config_test.cpp` |
| `repo` 付きの DELETE | そのリポジトリの分だけ消える。テスト済み: `bot_config_test.cpp` |

## revisor.config-set

| 項目 | 内容 |
|---|---|
| 目的 | Cc が Revisor へ書くときに使う workflow token を保存する・消す |
| 口 | `PUT /v1/admin/revisor/config`。同じ道の GET は PR の領域が持つ |
| 認証と認可 | **管理** |
| 副作用 | token を置き換える・消す。次の要求から効く |
| 大きさ | 64 KiB |

要求は `workflow_token` (文字列か null、任意)。512 文字までで、制御文字は不可。省くと変えない。null か空で消す。
応答は 200 で `workflow_token_set:真偽` と `source` (`db` か `none`)。

| `error` | status | 条件 |
|---|---|---|
| 検査の文 (例: `workflow_token must not contain control characters`) | 400 | 形が合わない。`invalid_body` ではない |

状態: 送り直してよい。受け入れケース: 制御文字入り → 400、null → `workflow_token_set` が false。テスト済み: `bot_config_test.cpp`。

## line.channels

`line.channels` が一覧、`line.channel-secret-set` が PUT、`line.channel-secret-clear` が DELETE。LINE の中継の意味は
[line-webhook-relay.md](../feature/line-webhook-relay.md) にある。

| 項目 | 内容 |
|---|---|
| 目的 | LINE のチャネルごとの受け口と、秘密値があるかを読み、秘密値を入れる・消す |
| 口 | `GET /v1/admin/line-webhook/channels`、`PUT, DELETE …/channels/:channel/secrets/:field` |
| 認証と認可 | GET は **閲覧**、ほかは **管理** |
| 副作用 | 秘密値を置き換える・消す。次の webhook から効く |
| 大きさ | 64 KiB |

`:channel` は登録済みの名前、`:field` は `channel_secret` か `channel_access_token`。PUT の本文は `value` (必須、文字列。前後の空白を落として 1〜4096 文字)。

応答: 一覧は `channels[]` に `{name, webhook_path:"/hooks/line/<name>", services:文字列[], channel_secret_set:真偽, channel_access_token_set:真偽}`。
PUT と DELETE は `{ok:true, channel_secret_set, channel_access_token_set}`。

| `error` | status | 条件 |
|---|---|---|
| `unknown_channel`、`unknown_field` | 404 | 登録に無いチャネル、知らない項目 |
| `invalid_value` | 400 | `value` が無い、空、長すぎる。`detail` に文 |

状態: 送り直してよい。`channel_secret` を消すと、その webhook は 503 になる。

| 入力・状況 | 期待結果 |
|---|---|
| 保存した後の一覧 | `*_set` が true。値は出ない。テスト済み: `line_webhook_hub_test.cpp` |
| 登録に無いチャネル、空の値 | 404 / 400 で保存しない。テスト済み: `line_webhook_hub_test.cpp` |

## line.services

中継先のサービスごとの口。一覧の `line.services` と、書く口 6 つ (`line.relay-token-set`、`-clear`、`line.push-token-issue`、`-clear`、`line.push-enabled-set`、`line.keywords-set`)。

| 項目 | 内容 |
|---|---|
| 目的 | サービスへ渡す中継トークン、サービスが push に使うトークン、呼びかけの言葉を管理する |
| 認証と認可 | GET は **閲覧**、ほかは **管理** |
| 副作用 | そのサービスの設定を 1 つ変える。次の要求から効く |
| 大きさ | 64 KiB |

`GET /v1/admin/line-webhook/services` は `services[]` に `{name, channel, enabled:真偽, keywords:文字列[], relay_token_set:真偽, push_token_set:真偽, push_enabled:真偽}`。

| `…/services/:service/` の下 | 本文 | 応答 (`ok:true` に足す物) |
|---|---|---|
| `PUT relay-token` | `value:文字列` (1〜4096 文字) | `relay_token_set:true` |
| `DELETE relay-token` | - | `relay_token_set:false` |
| `POST push-token` | 読まない | `push_token:文字列` (平文。この応答だけ)、`push_token_set:true`。`cache-control: no-store` |
| `DELETE push-token` | - | `push_token_set:false` |
| `PUT push-enabled` | `enabled:真偽` | `push_enabled` |
| `PUT keywords` | `keywords:文字列[]` (20 個まで、各 1〜32 文字、重なり不可) | `keywords` (前後の空白を落とした物) |

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `unknown_service` | 404 | 登録に無いサービス | 設定 `services.line_webhook_targets` に足す |
| `invalid_value`、`invalid_keywords` | 400 | 形が合わない。`detail` に文 | 直して送る |
| `targets_setting_unreadable` | 409 | 登録の設定が壊れていて、書き換えられない | 登録の設定を直す |

状態: `push-token` の POST だけは、**送り直すたびに前のトークンが効かなくなる**。応答を失ったら発行し直してサービスへ貼る。ほかは送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| push トークンの発行 | 平文は 1 度だけ。一覧は `push_token_set` だけ。テスト済み: `line_webhook_hub_test.cpp` |
| 言葉の書き換え | そのサービスの行の `keywords` だけが変わる。テスト済み: `line_webhook_hub_test.cpp` |

## line.links

LINE のトーク (グループ・トークルーム・1 対 1) と、サービスの紐付け。`line.links` が一覧、`line.link-default` が PUT、`line.link-remove` が DELETE。

| 項目 | 内容 |
|---|---|
| 目的 | どのトークがどのサービスにつながっているかを見て、ふだんの相手を変える・解除する |
| 口 | `GET /v1/admin/line-webhook/links`、`PUT …/links/:id/default`、`DELETE …/links/:id` |
| 認証と認可 | GET は **閲覧**、ほかは **管理** |
| 副作用 | `default` は同じトークのほかの紐付けから「ふだんの相手」を外す。DELETE は紐付けを消す (サービスには知らせない) |

一覧は `links[]` に次の項目。`:id` は数字だけ。

| 項目 | 型 | 内容 |
|---|---|---|
| `id` | 整数 | 紐付けの番号 |
| `channel`、`service` | 文字列 | - |
| `talk_kind` | 文字列 | `group`、`room`、`user`、`unknown` |
| `talk_id_prefix` | 文字列 | トークの ID の先頭 5 文字。全体は出さない |
| `is_default` | 真偽 | ふだんの相手か |
| `linked_at` | 整数 | epoch ミリ秒 |

PUT と DELETE の応答は `ok:true`。無い `:id` は 404 `unknown_link`。
状態: PUT は送り直してよい。DELETE は 2 回目が 404 になるが、消えているので成功とみなしてよい。
受け入れケース: ふだんの相手の変更と解除。テスト済み: `line_webhook_hub_test.cpp`。

## line.webhook

| 項目 | 内容 |
|---|---|
| 目的 | LINE からの webhook を受け、署名を確かめてサービスへ振り分け、返事を LINE へ返す |
| 口 | `POST /hooks/line/:channel` |
| 認証と認可 | 公開側から来る。SSO を通さず、`X-Line-Signature` を、チャネルシークレットで本文のバイト列から確かめる |
| 副作用 | サービスの処理が動く。紐付けの記録が変わる。応答の後に LINE の reply API で返信する |
| 同時に進める数 | 専用の列。4 本と待ち 64 件。溢れたら 503 `busy`。1 つの webhook の中では回し先へ 16 件ずつ並行に送る |

要求は LINE の webhook の形 `{destination, events:[…]}`。`events` は配列でなければならない。
回し先は「サービス × トーク」で、1 件につき 1 回だけ送る。待ちの上限は 5 秒で、送り直さない。

応答は 200 で `{}`。回し先が無いときと、1 つでも成功したときも 200 である。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `not_found` | 404 | POST でない、有効なサービスの無いチャネル | 登録を直す |
| `payload_too_large` | 413 | 1 MiB を超える | - |
| `line_channel_not_configured` | 503 | チャネルシークレットが無い | `line.channel-secret-set` |
| `signature_rejected` | 401 | 署名が合わない、無い | シークレットを確かめる |
| `invalid_body` | 400 | `events` が無い | - |
| `upstream_failed` | 502 | 回し先が全部失敗した。何も返信しない | サービスを直す。送り直しは LINE に任せる |

状態:

- 同じ webhook がもう一度届けば、もう一度サービスへ送る (Cc は届いた物を覚えない)。二重の扱いは、サービスが `webhookEventId` で防ぐ。
- **一部の回し先だけが失敗しても 200 を返すので、その分は LINE から送り直されない。** 失敗は Cc のログ (サービス名と理由) にだけ残る。
- 返信の失敗も応答には出ず、ログにだけ残る。

| 入力・状況 | 期待結果 |
|---|---|
| 3 つの回し先のうち 1 つが 500 | 200。残り 2 つの返事を LINE へ送る。テスト済み: `line_webhook_hub_test.cpp` |
| 全部が時間切れ | 502 `upstream_failed`、返信なし。テスト済み: `line_webhook_hub_test.cpp` |

## line.push

| 項目 | 内容 |
|---|---|
| 目的 | サービスが、自分をふだんの相手にしているトークの全部へ、文を送る |
| 口 | `POST /hooks/line/:channel/push/:service` |
| 認証と認可 | SSO を通さない。`Authorization: Bearer <push トークン>`。さらに `push_enabled` が要る |
| 副作用 | LINE のトークへ文が届く |
| 大きさ | 64 KiB |
| 同時に進める数 | 列は `line.webhook` と同じ。サービスごとに 1 分 10 件 |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `requestId` | 文字列 | 必須 | 空白と制御文字を含まない ASCII 1〜64 文字。呼ぶ側が決め、送り直しでは同じ値を使う |
| `messages` | `{text:文字列}[]` | 必須 | 1〜3 件。`text` は 1〜1000 文字。知らない欄は断る |

応答は 200 で `sent:整数, failed:整数` (トークの数)。**`failed` があっても 200** なので、呼ぶ側は数を見る。
LINE への 1 回の上限は 5 秒で、16 トークずつ送る。97 トーク以上では、最悪で共通の 30 秒の期限を超えうる。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `not_found` | 404 | 有効なサービスでない、チャネルが違う | 登録を確かめる |
| `push_token_not_configured` | 503 | push トークンを発行していない | `line.push-token-issue` |
| `push_token_rejected` | 401 | トークンが合わない | 貼り直す |
| `push_disabled` | 403 | push を許していない | `line.push-enabled-set` |
| `payload_too_large` | 413 | 64 KiB を超える | 短くする |
| `invalid_body` | 400 | 形が合わない | 直して送る |
| `line_channel_not_configured` | 503 | アクセストークンが無い | `line.channel-secret-set` |
| `rate_limited` | 429 | 1 分 10 件を超えた | 時間を置いて同じ `requestId` で送り直す |
| `internal_error` | 500 | 送る相手の一覧を読めなかった。まだ何も送っていない | **新しい `requestId`** で送る。同じ `requestId` には 24 時間、同じ 500 を返す |

| 今の状態 | 同じ `requestId` を送ると |
|---|---|
| 送信中 | 終わるまで待って、同じ結果を返す |
| 終わった (24 時間以内) | 送らずに前の結果を返す。`failed` があっても送り直さない |
| Cc が起動し直した | もう一度送るが、`X-Line-Retry-Key` が同じなので LINE の側で二重にならない |
| 応答を失った、503 `handler_timeout` | 同じ `requestId` で送り直して結果を読む |

失敗したトークだけを送り直す口は無い。新しい `requestId` で送ると、届いたトークにも二度届く。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ `requestId` を 2 回 | 2 回目は送らずに前の結果。テスト済み: `line_webhook_hub_test.cpp` |
| LINE が 429 を返す | 200 で `failed` に数える。テスト済み: `line_webhook_hub_test.cpp` |

## chat-relay.targets

`chat-relay.targets` が一覧、`chat-relay.token-set` が PUT、`chat-relay.token-clear` が DELETE。中継の意味は
[discord-chat-relay.md](../feature/discord-chat-relay.md) にある。

| 項目 | 内容 |
|---|---|
| 目的 | Discord のチャットの中継先ごとに、中継トークンがあるかを読み、入れる・消す |
| 口 | `GET /v1/admin/discord-chat-relay/targets`、`PUT, DELETE …/targets/:target/secrets/:field` |
| 認証と認可 | GET は **閲覧**、ほかは **管理** |
| 副作用 | トークンを置き換える・消す。次の中継から効く |
| 大きさ | 64 KiB |

`:target` は登録済みの名前 (止めてある物も可)、`:field` は `relay_token` だけ。PUT の本文は `value` (必須、文字列。1〜4096 文字)。
応答: 一覧は `targets[]` に `{name, enabled:真偽, channel_ids:文字列[], relay_token_set:真偽}`。ほかは `{ok:true, relay_token_set}`。

| `error` | status | 条件 |
|---|---|---|
| `unknown_target`、`unknown_field` | 404 | 登録に無い中継先、知らない項目 |
| `invalid_value` | 400 | `value` が無い、空、長すぎる。`detail` に文 |

状態: 送り直してよい。受け入れケース: 保存と消去で応答に値を含めない、未登録は 404。テスト済み: `chat_relay_surface_test.cpp`。

## budget.org

Cc 自身が組織の API キーで呼ぶ AI の予算。予算の意味は [org-key-budget.md](../feature/org-key-budget.md) にある。
`budget.*` は**読む口も含めて全部が「管理」**で、クライアントの鍵では使えない。

| 項目 | 内容 |
|---|---|
| 目的 | 組織の上限と使った分を読み、ベンダーごとの上限を決める |
| 口 | `GET /v1/admin/budgets/org` (両方)、`GET, PUT /v1/admin/budgets/org/:vendor` |
| 認証と認可 | **管理** |
| 副作用 | PUT は上限の全部を置き換え、変更の記録を 1 行残す |
| 大きさ | 16 KiB |

`:vendor` は `anthropic` か `openai`。金額は USD の数、回数は整数で、null は上限なし。

PUT の本文 (知らない欄は断る)。`上限` は `{usd:数か null (0〜1000000), turns:整数か null (0〜1000000000)}` で、両方の欄が必須。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `day` | 上限 | 必須 | 日本時間の 1 日 |
| `month` | 上限 | 必須 | 日本時間の 1 か月。`usd` は null にできない |
| `reserve_usd` | 数 | 必須 | 0〜`month.usd` |
| `reason` | 文字列 | 任意 | 500 文字まで |

GET の応答は `{vendor, config:{day, month, reserve_usd} か null, usage, reserve_ok:真偽}`。両方の GET は `orgs[]` に包む。
`config` は決めていなければ null。`usage` は `{day, month}` で、それぞれ `{settled:{usd, turns}, reserved:{usd, turns}}`。PUT は `ok:true`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `vendor_not_found` | 404 | 知らない `:vendor` | - |
| `invalid_body` | 400 | 形が合わない | 直して送る |
| `invalid_config` | 400 | `issues[]` の `code` が `org_month_missing` (月の金額が無い) か `reserve_exceeded` (取り置きが月を超える) | 直して送る |

状態: 送り直してよいが、記録は送った数だけ増える。受け入れケース: 管理トークンなしの GET → 401、旗が切の PUT → 503 `ai_disabled`。テスト済み: `ai_budget_test.cpp`。

## budget.self

| 項目 | 内容 |
|---|---|
| 目的 | Cc 自身の段の上限と使った分を読む・決める |
| 口 | `GET, PUT /v1/admin/budgets/self` |
| 認証と認可 | **管理** |
| 副作用 | PUT は上限を置き換え、変更の記録を残す |

PUT の本文は `day` と `month` (どちらも `budget.org` の上限の形、必須)、`reason` (任意、500 文字まで)。応答は `ok:true`。
GET の応答は `config:{day, month} か null` と `usage` (`budget.org` と同じ形)。null は、この段の上限が無いこと。
エラーは `invalid_body` だけ。組織の上限より大きくても断らない (どちらか狭い方で止まる)。状態は `budget.org` と同じ。
受け入れケース: 上限の設定と記録は TS 版と同じ形。テスト済み: `ai_budget_test.cpp`。

## budget.stop

| 項目 | 内容 |
|---|---|
| 目的 | Cc の AI を今すぐ止める・動かす |
| 口 | `GET /v1/admin/budgets/stop` (`budget.stop-get`)、`PUT` 同じ道 (`budget.stop`) |
| 認証と認可 | **管理** |
| 副作用 | 次の AI の要求から断る。答えている途中の 1 回は止めない |

PUT の本文は `stopped:真偽` (必須) と `reason` (任意、500 文字まで)。応答は `ok:true`。
GET の応答は `stopped:真偽, reason:文字列, updated_at:整数か null` (一度も触っていなければ null)。
エラーは `invalid_body` だけ。旗 `CONCORDIA_AI` が切のとき PUT は 503 `ai_disabled` (AI も動かない)。
状態: 送り直してよいが、記録は送った数だけ増える。受け入れケース: 旗が切の PUT → 503、GET → 200。テスト済み: `ai_budget_test.cpp`。

## budget.ledger

`budget.ledger` は精算した呼び出し、`budget.refusals` は予算で断った数、`budget.log` は上限を変えた記録。どれも新しい順。

| 項目 | 内容 |
|---|---|
| 目的 | 費用の内訳と、断った理由と、誰がいつ変えたかを読む |
| 口 | `GET /v1/admin/budgets/{ledger, refusals, log}` |
| 認証と認可 | **管理** |
| 副作用 | なし |

問い合わせ (どれも任意。合わない値は断らずに既定にする)。

| 項目 | 型 | 値域 |
|---|---|---|
| `limit` | 整数 | 1〜200。既定 50 |
| `offset` | 整数 | 既定 0 |
| `since` | 数 | epoch ミリ秒。`ledger` と `refusals` だけ |
| `company_id` | 文字列 | `ledger` だけ。会社で絞る |

応答は `total, limit, offset` と、次の配列。

| 口 | 配列 | 1 行の項目 |
|---|---|---|
| `ledger` | `entries` | `id, at, session_id, launch_kind, vendor, model, company_tier, subject_tier, input_tokens, output_tokens, cache_read_tokens, cache_write_tokens, web_search_requests, web_fetch_requests, usd, turns, estimated:真偽, price_version` |
| `refusals` | `refusals` | `id, reason, stage, tier_key, company_id, session_id, count, first_at, last_at` |
| `log` | `entries` | `id, at, action, target, before, after, reason` |

`session_id` は、C++ 版では使った機能の名前 (`ai:assistant_chat` など) である。
`refusals[].reason` に C++ 版が書くのは `stopped`、`required_limit_missing`、`uncountable`、`org_tier`、`self_tier`、`stage` は `call`。
`log[].action` は `org.put`、`self.put`、`stop.put`。TS 版が書いた行には、ほかの値もある。
エラーは共通のとおり。受け入れケース: 記録の応答は TS 版と同じ。テスト済み: `ai_budget_test.cpp`。

## budget.companies

会社と人ごとの配分は C++ 版では持たない。画面が壊れないように、一覧だけを空で返す (**管理**、副作用なし)。

| 口 | 応答 (200) |
|---|---|
| `GET /v1/admin/budgets/companies` | `companies:[]` |
| `GET /v1/admin/budgets/people` | `people:[], total:0, limit, offset` |
| `GET /v1/admin/budgets/hmac-keys` | `keys:[], write_version:null, missing_versions:[]` |

この 3 つの下のほかの道と、書く method は、404 `not_ported` と `detail`。書く method は旗が切なら先に 503 `ai_disabled` になる。
受け入れケース: 一覧は空、`PUT …/companies/hq` は 404。テスト済み: `ai_budget_test.cpp`。

## clients.list

CLI と MCP が使う鍵の管理。鍵の意味は [cc-interfaces.md](../feature/cc-interfaces.md) にある。
`clients.*` は**読む口も含めて全部が「管理」**で、応答はいつも `cache-control: no-store`。GET でも POST でもない method は 405 `method_not_allowed`。

| 項目 | 内容 |
|---|---|
| 目的 | 人が、発行した鍵と、与えられるグループの名前を見る |
| 口 | `GET /v1/admin/interface-clients` |
| 認証と認可 | **管理** |
| 副作用 | なし |

| 応答の項目 | 型 | 内容 |
|---|---|---|
| `clients[]` | `{id, name, grants:文字列[], owner_user_id:文字列か null, created_at:整数, last_used_at:整数か null, revoked_at:整数か null}` | 新しい順。失効した物も出る。平文もハッシュも出ない |
| `groups` | 文字列の配列 | 操作の一覧のグループ |
| `enabled` | 真偽 | 旗が入か |

`last_used_at` は 1 分に 1 度まで書く。エラーは共通のとおり。受け入れケース: 一覧に平文が出ない。テスト済み: `interfaces_test.cpp`。

## clients.create

| 項目 | 内容 |
|---|---|
| 目的 | 人が、AI やスクリプトに渡す鍵を作る |
| 口 | `POST /v1/admin/interface-clients` |
| 認証と認可 | **管理** |
| 副作用 | 鍵が 1 つ増える |
| 大きさ | 16 KiB |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` | 文字列 | 必須 | 1〜60 文字。同じ名前でも断らない |
| `grants` | 文字列の配列 | 必須 | 1〜100 件。`<グループ>:read` か `<グループ>:write`。グループは `*` も可。`human` は不可 |
| `owner_user_id` | 文字列 | 任意 | 1〜200 文字。結ぶと、読む操作でその人の分も見える |

知らない欄は断る。応答は 201 で `client` (`clients.list` の 1 件) と `token` (平文。この応答だけ)。

| `error` | status | 条件 |
|---|---|---|
| `invalid_body` | 400 | 形が合わない、知らないグループ、`human` |
| `interfaces_disabled` | 503 | 旗が切 |

状態: **送り直すと鍵がもう 1 つできる** (冪等にする ID は無い)。応答を失ったら、一覧で見覚えのない鍵を探して失効させ、作り直す。

| 入力・状況 | 期待結果 |
|---|---|
| `grants:["cards:human"]` | 400。テスト済み: `interfaces_test.cpp` |
| 作った鍵で、与えていない操作を呼ぶ | 403 `grant_missing`。テスト済み: `interfaces_test.cpp` |

## clients.revoke

`POST /v1/admin/interface-clients/:id/revoke`。鍵を失効させる (**管理**)。次の要求から 401 `invalid_client_token` になり、元へは戻せない。
本文は読まない。応答は `ok:true`。

| `error` | status | 条件 |
|---|---|---|
| `not_found` | 404 | 無い鍵、もう失効している鍵 |
| `interfaces_disabled` | 503 | 旗が切 (そのとき鍵は 1 つも通らない) |

状態: 結果が不明なら送り直してよい。404 は、失効が済んでいることを `clients.list` の `revoked_at` で確かめる。
受け入れケース: 失効した鍵 → 401、2 度目の失効 → 404。テスト済み: `interfaces_test.cpp`。

## clients.calls

`GET /v1/admin/interface-clients/calls`。鍵で書いた操作の記録を、新しい順に読む (**管理**、副作用なし)。
問い合わせは `limit` (整数、1〜500、既定 100。数字でなければ 100)。

応答は `calls[]` に `{client_id, name:文字列か null, operation, status:整数, called_at:整数}`。`name` は鍵の行が無ければ null。
残すのは `write` の操作だけで、要求の中身は残さない。90 日で消す。`status` は、その操作の口が返した番号である (期限で 503 になった要求にも、後で終わったときの番号が入る)。
受け入れケース: 操作の名前だけが残り、本文は残らない。テスト済み: `interfaces_test.cpp`。

## interfaces.self

| 項目 | 内容 |
|---|---|
| 目的 | `concordia-mcp` が起動のときに、鍵で使える操作を聞いて、道具を絞る |
| 口 | `GET /v1/interfaces/self` |
| 認証と認可 | **鍵**だけ。loopback でも鍵が無ければ 401 |
| 副作用 | なし (鍵の `last_used_at` は変わる) |

要求は無い。応答は 200 で `name:文字列, grants:文字列[], operations:文字列[]` (操作の一覧の名前)。

| `error` | status | 条件 |
|---|---|---|
| `client_token_required` | 401 | 鍵のヘッダーが無い |
| `method_not_allowed` | 405 | GET / HEAD でない |

受け入れケース: `cards:read` と `testing:write` の鍵 → `cards.list`、`testing.claim`、`testing.release`。テスト済み: `interfaces_test.cpp`。
