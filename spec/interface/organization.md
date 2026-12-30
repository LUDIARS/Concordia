---
type: interface
title: "組織と名簿の API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# 組織と名簿の API

一覧と共通の決まりは [README.md](README.md)。

## 共通

| 項目 | 内容 |
|---|---|
| 対象 | 部署・チーム・依頼者メモ・子会社の口は、組織モードだけ。ソロでは、どの method も 404 `not_found` (`detail` 付き) |
| 旗 | 上の 4 つを書くには `CONCORDIA_ORG_WRITE=1`。切なら 503 `org_write_disabled`。プロジェクトを書くには `CONCORDIA_PROJECT_CODES_WRITE=1`。切なら 503 `project_codes_write_disabled` |
| 断る順 | ソロの 404 → 認証 → 部品が無い 503 (`org_registry_unavailable`、`project_codes_unavailable`) → 旗の 503 → 本文の 400 → 404・409 |
| 本文の大きさ | 部署・チーム・依頼者メモ・子会社は 512 KiB、プロジェクトは 256 KiB、名簿は 64 KiB。超えると 413 ではなく 400 (`Expected object, received null`) |
| 本文の error | 400。`error` は `invalid_department`、`invalid_team`、`invalid_profile`、`invalid_body` など口ごとに違い、`detail` は `{formErrors, fieldErrors}` |
| 時刻 | epoch ms の整数 |
| 子会社を選ぶ `subsidiary_id` | query で省くか空なら本社。知らない ID は error にならず、空の一覧になる |
| 長さ | 断りの無い「文字」は UTF-16 の単位で数える |

本文の「厳密」は、知らない鍵があれば 400 にすること。「緩い」は、知らない鍵を黙って捨てること。

## 補足

チェーンの `timeoutMs` は、コードにある 1 回ごとの上限から決めた宣言で、今の動きではない。今は、どの口も終わるまで答えず、
30 秒で 503 `handler_timeout` になる。仕事は続く。

組織の口で写していない物 (`/v1/subsidiaries/:id/delegations`、`/patrol-defaults`、`/discord/guild` など) は 404 `not_ported`。

## teams.departments

| 項目 | 内容 |
|---|---|
| 目的 | 画面と道具が、部署とその方針を一覧で読む |
| 口 | `GET /v1/departments` |
| 認証と認可 | 閲覧。鍵は `teams:read` |
| 副作用 | なし |

要求 (query): `subsidiary_id` (任意)、`all_organizations=1` (全社。`subsidiary_id` より先に効く)、`include_archived=1`。どれも `1` 以外は切と同じ。

応答 200: `departments:部署[]`。並びは `sort_order`、名前、ID。部署の形は次のとおり。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`name`、`slug`、`description`、`rules_text` | 文字列 | |
| `subsidiary_id`、`use_case_id`、`discord_forum_id` | 文字列か null | `subsidiary_id` の null は本社 |
| `sort_order`、`created_at`、`updated_at` | 整数 | |
| `archived_at` / `archived` | 整数か null / 真偽 | |
| `is_default` | 真偽 | 会社ごとに 1 つまで |
| `settings_json` | 文字列 | 保存した値のまま |
| `settings` / `settings_error` | [設定](#部署の設定)か null / 文字列か null | 保存した値が読めなければ `settings` が null、理由が `settings_error` に入る。一覧は落ちない |
| `effective_output` | 項目ごとの真偽か null | `inherit` を解いた値。`settings` が null なら null。子会社の `general`、`general-affairs` では、`thinking`・`intermediate`・`inject_transcript`・`context_usage` の `inherit` は偽 |

| 入力・状況 | 期待結果 |
|---|---|
| `subsidiary_id` を省く | 本社の、廃止していない部署だけ |
| 設定の JSON が壊れた行 | 200。その行だけ `settings: null` (テスト済み: `org_registry_test.cpp`) |

### 部署の設定

厳密。省いた項目は既定で埋める。

| 項目 | 型と値域 | 既定 |
|---|---|---|
| `launch` | `template` 1〜200、`provider` 1〜50、`model` 1〜200、`reasoning_effort` 1〜50、`project` (プロジェクト名)。どれも任意。`template` と `provider` は同時に置けない | `{}` |
| `projects` | プロジェクト名の配列、200 件まで。大小を無視して重複しない | `[]` |
| `output` | `thinking`、`status_card`、`session_info_card`、`cost_report`、`intermediate`、`inject_transcript`、`context_usage`、`session_end_report`、`working_post`。値は `inherit` / `on` / `off` | すべて `inherit` |
| `private` | `enabled:真偽`、`approver_min_role:manager / executive` | `false`、`manager` |
| `startup_inject` / `auto_check` | `full` / `initial-only`、`on` / `off` | `full`、`on` |
| `consult_tools` / `audience` | `restricted` / `all`、`standard` / `non-engineer` | `restricted`、`standard` |
| `consult_roles` | `{role:1〜100 文字, folder:engineer / planner / designer / sound / general}` の配列、100 件まで | `[]` |
| `budget` | 受けて捨てる | - |

プロジェクト名は、英数字で始まり、英数字と `.` `_` `-` だけの 1〜64 文字。`launch.project` は、`projects` が空でなければその中の名前。

## departments.get

| 項目 | 内容 |
|---|---|
| 目的 | 部署を 1 件読む |
| 口 | `GET /v1/departments/:id` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求は `:id` だけ。応答 200: `department`。形は [`teams.departments`](#teamsdepartments) の 1 件と同じ。廃止した部署も返す。

エラー: 無い ID は 404 `department_not_found`。一覧を読み直す。

| 入力・状況 | 期待結果 |
|---|---|
| ある部署 | 200 (テスト済み: `org_registry_test.cpp`) |
| 無い部署 | 404 (同上) |

## departments.create

| 項目 | 内容 |
|---|---|
| 目的 | 管理画面で部署を作る |
| 口 | `POST /v1/departments` |
| 認証と認可 | 管理 |
| 副作用 | 部署を 1 行足す。`is_default: true` なら、同じ会社の今の既定を外す |

要求 (厳密):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` | 文字列 | 必須 | 前後の空白を除いて 1〜100 文字 |
| `slug` | 文字列 | 必須 | 1〜100 文字。小文字の英数字を `-` 1 つでつなぐ |
| `subsidiary_id`、`use_case_id` | 文字列か null | 任意 | 1〜120 文字 |
| `description` / `rules_text` | 文字列 | 任意 | 2000 / 50000 文字まで。既定は空 |
| `settings` | [設定](#部署の設定) | 任意 | 既定は `{}` |
| `sort_order` | 整数 | 任意 | ±1000000。既定は 0 |
| `is_default` | 真偽 | 任意 | |

応答 201: `department`。`effective_output` は、全体の「思考を出す」を切として解く。正しい値は一覧で読む。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_department` | 400 | 形が違う。`launch.provider` が `claude`・`codex`・`codex-sdk`・`gemini`・`agy`・`grok`・`gemma4-12` 以外、または有効でないテンプレート (この 2 つの `detail` は文) | 本文を直す |
| `subsidiary_not_found` | 404 | 会社が無い | 会社を選び直す |
| `department_projects_outside_subsidiary_scope` | 400 | 子会社の関係プロジェクトに無い。`outside` に並ぶ | 先に子会社へ割り当てる |
| `use_case_not_assignable` | 400 | ユースケースが無いか廃止済み | 選び直す |
| `department_slug_taken` | 409 | 同じ会社で `slug` が重なる | `slug` を変える |

状態: 結果が不明なら一覧で `slug` を確かめる。同じ本文の送り直しは 409 になり、二重にはならない。

| 入力・状況 | 期待結果 |
|---|---|
| 正しい本文 | 201 (テスト済み: `org_registry_test.cpp`) |
| 同じ会社で同じ `slug` | 409 `department_slug_taken` |

## departments.update

| 項目 | 内容 |
|---|---|
| 目的 | 部署の一部を直す |
| 口 | `PATCH /v1/departments/:id` |
| 認証と認可 | 管理 |
| 副作用 | 渡した項目だけ書き換える。`settings` は丸ごと置き換わり、省いた項目は既定へ戻る |

要求 (厳密): [`departments.create`](#departmentscreate) と同じ項目で、すべて任意。`subsidiary_id` は受けない (400)。`use_case_id: null` は外す。
応答 200: `department`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_department`、`department_projects_outside_subsidiary_scope`、`use_case_not_assignable`、`department_slug_taken` | 作るときと同じ | 同じ | 同じ |
| `department_not_found` | 404 | 無い | 一覧を読み直す |
| `department_archived` | 409 | 廃止した部署を既定にしようとした | 先に戻す |

状態: 版の確かめは無く、後から書いた方が残る。同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| `{"settings": {"projects": ["A"]}}` | 200。`output` などは既定に戻る |
| 知らない鍵 | 400 (テスト済み: `org_registry_test.cpp`) |

## departments.archive と departments.restore

| 項目 | 内容 |
|---|---|
| 目的 | 部署を廃止する、元へ戻す。消す口は無い |
| 口 | `POST /v1/departments/:id/archive`、`POST /v1/departments/:id/restore` |
| 認証と認可 | 管理 |
| 副作用 | `archived_at` を書く。廃止すると既定も外れ、戻しても既定には戻らない |

要求の本文は読まない。応答 200: `department`。エラー: 404 `department_not_found`。

状態: すでにその状態なら何も書かず 200。送り直してよい。属するチームはそのまま残る。

| 入力・状況 | 期待結果 |
|---|---|
| 既定の部署を廃止 | 200、`is_default: false` |
| 無い部署 | 404 (テスト済み: `org_registry_test.cpp`) |

## teams.list

| 項目 | 内容 |
|---|---|
| 目的 | 画面と道具と Actio の同期が、会社のチームを読む |
| 口 | `GET /v1/teams` |
| 認証と認可 | 閲覧。鍵は `teams:read` |
| 副作用 | なし |

要求 (query): `subsidiary_id` (任意)。応答 200: `teams:チーム[]`。並びは名前。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`name`、`slug`、`rules_text`、`settings_json` | 文字列 | |
| `settings` | [設定](#チームの設定) か null | 読めない設定は null |
| `settings_error` | 文字列 | 設定が読めないときだけ。直す所の文 |
| `subsidiary_id`、`department_id`、`discord_category_id` | 文字列か null | |
| `repos` | 文字列の配列 | リポジトリの origin |
| `created_at`、`updated_at` | 整数 | |
| `suspended_at` / `suspended` | 整数か null / 真偽 | |

1 つのチームの設定が読めなくても、一覧は返す。そのチームだけ `settings` が null になり、`settings_error` が付く。

| 入力・状況 | 期待結果 |
|---|---|
| 正しい行だけ | 200 (テスト済み: `org_registry_test.cpp`) |
| 設定に知らない鍵がある行が 1 つある | 200。その行だけ `settings` が null (同上) |
| Actio の同期 (10 秒で切る) | `id`・`slug`・`name`・`settings` を使う。`repo_ids` も探すが、この口は `repos` しか返さない。失敗したら、Actio は前の写しで続ける |

### チームの設定

厳密。すべて任意。

| 項目 | 型と値域 |
|---|---|
| `retire_empty_legacy_channels` | 真偽 |
| `discord_role_names` | 1〜100 文字の配列、20 件まで。重複、`@` で始まる名前、制御文字は不可 |
| `discord_member_tags` | 役職の名前 → 印の配列 (10 件まで、1 つ 1〜32 字)。鍵は `discord_role_names` にある名前 |
| `extra_channels` | 1〜100 文字の配列、20 件まで。重複と、決まった面の名前は不可 |
| `revisor_lane` / `test_policy` | `local` / `github`、`confirm-queue` / `custos-unity` |
| `worktree` / `visibility` | `allowed` / `repo-root-only`、`public` / `private` |
| `pr_rules` | `{base: git の枝の名前 1〜200, push: "revisor"}` |
| `vibes_defaults` | `{claim_sec: 1〜86400}` |

## teams.create と teams.update

| 項目 | 内容 |
|---|---|
| 目的 | 管理画面でチームを作る、直す |
| 口 | `POST /v1/teams`、`PATCH /v1/teams/:id` (slug は不可) |
| 認証と認可 | 管理 |
| 副作用 | チームと所属リポジトリを書く。`CONCORDIA_TEAM_DISCORD=1` なら、答えた後に、Discord のカテゴリ・面・役職を合わせ、監査カードを出す |

要求 (緩い)。`PATCH` ではすべて任意。`settings` と `repos` は丸ごと置き換わる。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` / `slug` | 文字列 | 必須 | 部署と同じ。`slug` は全社で 1 つ |
| `subsidiary_id` | 文字列か null | 任意 | 作るときだけ。`PATCH` では**黙って捨てる** |
| `department_id` | 文字列か null | 任意 | 同じ会社の、廃止していない部署 |
| `repos` | 文字列の配列 | 任意 | 1〜500 文字、200 件まで。重複不可 |
| `settings` | [設定](#チームの設定) | 任意 | |
| `rules_text` | 文字列 | 任意 | 50000 文字まで |

応答: 作ると 201、直すと 200。`team`。形は [`teams.list`](#teamslist) の 1 件。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_team` | 400 | 形が違う | 本文を直す |
| `department_not_found`、`department_archived`、`department_not_owned_by_requested_organization` | 400 | 部署を使えない | 選び直す |
| `subsidiary_not_found` / `not_found` | 404 | 会社 / チームが無い | 一覧を読み直す |
| `team_slug_taken` | 409 | `slug` が重なる | `slug` を変える |

状態: DB は 1 度に決まる。Discord の分は 1 本の列 (待ち 256 件) で後から行い、溢れや失敗は記録だけに残る。作る口の送り直しは 409、直す口の送り直しは同じ値になる (監査カードはもう 1 枚出る)。

| 入力・状況 | 期待結果 |
|---|---|
| 作る | 201。面と監査カードが続く (テスト済み: `team_discord_test.cpp`) |
| 同じ `slug` で作る | 409 (テスト済み: `org_registry_test.cpp`) |

## teams.suspend と teams.resume

| 項目 | 内容 |
|---|---|
| 目的 | チームを一時停止する、再開する |
| 口 | `POST /v1/teams/:id/suspend`、`POST /v1/teams/:id/resume` (slug も可) |
| 認証と認可 | 管理 |
| 副作用 | `suspended_at` を書く。変わったときだけ、Discord の面と監査カードが後から続く |

要求の本文は読まない。応答 200: `team`。エラー: 404 `not_found`。
状態: すでにその状態なら何も書かず 200。送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 動いているチームへ `resume` | 200。知らせは出ない (テスト済み: `team_discord_test.cpp`) |
| 無いチーム | 404 |

## teams.assign-role

| 項目 | 内容 |
|---|---|
| 目的 | チームに登録した Discord の役職を、指定した人に付ける、外す |
| 口 | `POST /v1/teams/:id/role-assignments` (slug は不可) |
| 認証と認可 | 管理。`CONCORDIA_ORG_WRITE` は見ない |
| 副作用 | Discord の役職、監査の行 (依頼と 1 人ずつの結果)、監査カード |
| 旗 | `CONCORDIA_TEAM_DISCORD=1`。無ければ 503 `discord_unavailable` |
| `retainMs` / `durable` / `cancel` | 3600000 / `true` (監査の行) / `cooperative` |
| 同時に進める数 | サーバーごとに 1。ほかは待つ |

要求 (厳密): `role_name` (1〜100 文字、必須)、`action` (`add` / `remove`、必須)、`discord_user_ids` (17〜20 桁、1〜50 件、必須)、`reason` (1〜400 文字、必須。**検査だけで、記録に残さない**)、`dry_run` (任意)。

チェーンの形:

```text
assign-role
├─ choose-role                       役職を決める
├─ member × 人数 (上限 50、順番)      after choose-role
└─ audit-card  (任意)                after member
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `choose-role` | - | 必須 | `role_id` | `role-not-configured`、`role-not-found`、`role-name-ambiguous`、`unsafe-role`、`discord-denied` (不可)、`discord-unavailable` (可) | Discord 1 回 | 上限 45 秒 |
| `member`。`key` は利用者 ID | `choose-role` | 任意 | `status:added / already_has / removed / not_has / not_member` | `discord-unavailable` (可)、`discord-denied`、`bot-cannot-manage-role`、`role-changed` (不可) | Discord 1〜5 回 | 1 回の上限 45 秒 (429 の待ち直しを含む) |
| `audit-card` | `member` | 任意 | なし (知らせだけ) | `dropped` (不可) | Discord | 後から |

深さ 2、単位は最大 53。1 人の失敗で残りを止めない。最悪の合計は `timeoutMs` を超えるので、期限で打ち切った人は `timed_out` にする。

応答 (今) 200: `role_id`、`dry_run`、`results:{discord_user_id, status, reason?}[]`。`status` は上の値と `failed`。`reason` は `failed` のときだけ `discord_unavailable` / `discord_denied` / `bot_cannot_manage_role` / `role_changed`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_role_assignment` | 400 | 形が違う | 直す |
| `team_not_found` | 404 | チームが無い | 一覧を読み直す |
| `role_not_configured`、`role_not_found`、`role_name_ambiguous`、`unsafe_role`、`role_changed`、`discord_denied` | 409 | 役職を扱えない | チームの設定か Discord を直す |
| `discord_unavailable` | 503 | 旗が切、子会社が無効、Discord が答えない | 直して送り直す |

状態: 付いている人へ付けても `already_has` なので、送り直してよい (監査の行は増える)。30 秒で切れても仕事は続くので、結果は送り直すか監査の行で確かめる。

| 入力・状況 | 期待結果 |
|---|---|
| 登録した役職を 1 人へ | 200 `added` (テスト済み: `team_discord_test.cpp`) |
| 50 人で 30 秒を超える | 今は 503 `handler_timeout` で、処理は続く。直した後は `pending`、残りは push |
| 1 人だけ退会している | 200。その人だけ `not_member` |

## teams.assign-role-by-tag

| 項目 | 内容 |
|---|---|
| 目的 | 表示名の印 (`discord_member_tags`) でメンバーを選び、役職を付ける |
| 口 | `POST /v1/teams/:id/role-assignments/by-tag` |
| 認証と認可・副作用・旗 | [`teams.assign-role`](#teamsassign-role) と同じ |
| `retainMs` / `durable` / `cancel` | 3600000 / `true` / `cooperative` |

要求 (厳密): `role_name`、`action` (`add` だけ)、`reason`、`dry_run`。形は `teams.assign-role` と同じ。

チェーンの形: `list-members` (全メンバーを 1000 人ずつ読む) → `choose-role` → `member-batch × (選んだ人数 / 25、上限 200、順番)` → `audit-card` (任意)。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `list-members` | - | 必須 | `matched:整数, ambiguous:Id[]` | `permission-or-intent` (不可)、`discord-request-failed` (可) | Discord。1000 人ごとに 1 回 | 1 回の上限 45 秒 |
| `choose-role`、`audit-card` | 前の単位 | 同じ | 同じ | 同じ | 同じ | 同じ |
| `member-batch`。`key` は組の番号 | `choose-role` | 任意 | `added, already_has, failed:整数` | 同じ | Discord | 25 人ごと |

深さ 2、単位は最大 204。超える人数は `unit-limit`。今のコードには、選ぶ人数の上限が無い。

応答 (今) 200: `dry_run`、`counts:{matched, added, already_has, ambiguous, failed}`、`results:{discord_user_id, status}[]`。`status` は `added` / `already_has` / `ambiguous` / `failed`。`failed` の理由は返さない。

エラー: `teams.assign-role` の表に加えて、503 `members_unavailable`。`reason` は `guild_unavailable` / `permission_or_intent` / `discord_request_failed`。400 `invalid_role_assignment` に `detail` は付かない。

状態: 送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| `dry_run: true` | 200。Discord も監査カードも変えない (監査の行は残る) |
| 2 つの役職の印に当たる人 | `ambiguous`。付けない (テスト済み: `team_discord_test.cpp`) |
| 人数が多く 30 秒を超える | 今は 503、処理は続く |

## teams.post-card

| 項目 | 内容 |
|---|---|
| 目的 | Actio や朝礼などの道具が、チームの面へ報告カードを出す |
| 口 | `POST /v1/teams/:id/cards` (slug も可) |
| 認証と認可 | **閲覧**。`CONCORDIA_ORG_WRITE` には依らない |
| 副作用 | Discord に投稿を 1 つ |
| 旗 | `CONCORDIA_TEAM_DISCORD=1`。無ければ 503 `team_discord_disabled` |
| `retainMs` / `durable` / `cancel` | 3600000 / 今は `false` (再起動で消える) / `none` |

要求 (厳密): `kind`、`title` (1〜200 文字)、`body` (1〜20000 文字)。すべて必須。
`kind` と出す面: `standup` は目標、`meeting` と `review` は通知の面、`task-kanban` と `issue-hypothesis` はタスクボード、`delay` と `adjust` は管理。

チェーンの形: `post-card` → `deliver`。深さ 2、単位は最大 2。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `deliver` | - | 必須 | `channel_id, message_id` | `surface-missing`、`channel-unusable` (不可)、`discord-unavailable`、`dropped` (可)、結果不明は `effect: unknown` | Discord 2 回 | 1 回の上限 45 秒 |

応答 (今) 202: `accepted: true`、`team_id`、`kind`。**Discord へ出せたかは返らず、失敗は記録だけに残る。**

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `not_found` | 404 | チームが無い | ID を確かめる |
| `invalid_card` | 400 | 形が違う | 直す |
| `team_surface_missing` | 409 | `delay`・`adjust` の面が無い | チームの面を作り直す |
| `team_discord_disabled` | 503 | 旗が切 | 旗を入れる |

状態: 番号を渡す欄が無く、送り直すと 2 枚出る。202 の後の失敗は、呼ぶ側から分からない。

| 入力・状況 | 期待結果 |
|---|---|
| この機械の道具から | 202 (テスト済み: `team_discord_test.cpp`) |
| 外の番地から | 403 `loopback_only` (同上) |
| 列が 256 件で溢れる | 今は 202 のまま捨てる。直した後は `dropped` を push で返す |

## teams.discussion-attachments

| 項目 | 内容 |
|---|---|
| 目的 | 記録にある議論の投稿の添付を、Discord から取り直して、この機械の道具が読めるようにする |
| 口 | `GET /v1/teams/:id/discussion/messages/:messageId/attachments` |
| 認証と認可 | 閲覧 |
| 副作用 | この機械の一時フォルダへ保存する。7 日より古い保存分を消す |
| `retainMs` / `durable` / `cancel` | 3600000 / `false` / `cooperative` |

要求: `:id` は英数字と `_` `-` の 1〜64 字、`:messageId` は 15〜25 桁。組織モードでなくても、表が無ければ 503 で答える。

チェーンの形: `read-post` → `image × 添付の画像 (上限 4)` と `file × ほかの添付 (上限 10)` を順番に。深さ 2、単位は最大 16。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `read-post` | - | 必須 | 添付の一覧 | `discord-api-error` (可) | Discord 1 回 | 上限 45 秒 |
| `image`。`key` は添付の ID | `read-post` | 必須 | `path, size` | `store-failed`。20 MiB 超、PNG・JPEG・GIF・WebP 以外 (不可) | Discord の CDN | 上限 15 秒 |
| `file`。`key` は添付の ID | `image` | 必須 | `path, size` | `store-failed`。25 MiB 超 (不可) | Discord の CDN | 上限 30 秒 |

応答 200: `ref` (`discord:<channel>/<message>`)、`channel_id`、`message_id`、`attachments:{kind: image / file, name, size, path, url}[]`。`path` はこの機械の中の場所。添付が無ければ、外へ出ずに空の配列。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_id` | 400 | 形が違う | 直す |
| `not_found` | 404 | 記録に無い投稿 | 記録された後に読む |
| `team_discussion_unavailable`、`discord_read_unavailable` | 503 | 表が無い / Discord の設定が無い | 設定する |
| `discord_api_error` | 502 | 投稿を読めない | 時間を置く |
| `store_failed` | 502 | 数・大きさ・形式の上限、CDN の失敗。`detail` に理由の文 | 理由に従う |

状態: 同じ投稿の保存は上書きせず、送り直してよい。失敗すると、その種類 (画像かファイル) の今回の分だけ消す。

| 入力・状況 | 期待結果 |
|---|---|
| 画像 1 枚 | 200 (テスト済み: `team_discussion_test.cpp`) |
| ファイルが多く 30 秒を超える | 今は 503 `handler_timeout`。保存は続き、その間、作業の列の 1 本が埋まる |
| 途中の 1 つが失敗 | 502 `store_failed` (テスト済み: 同上) |

## teams.cost

| 項目 | 内容 |
|---|---|
| 目的 | チームのコストの系列。C++ 版には元の記録が無い |
| 口 | `GET /v1/teams/:id/cost` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求の query は読まない。成功の応答は無く、いつも 503 `metrics_unavailable`。チームがあるかも見ない。送り直しても変わらない。

| 入力・状況 | 期待結果 |
|---|---|
| どの ID でも | 503 (テスト済み: `org_registry_test.cpp`) |

## requester-profiles.list

| 項目 | 内容 |
|---|---|
| 目的 | 依頼した人についてのメモを読む。個人の情報を含む |
| 口 | `GET /v1/requester-profiles` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求 (query): `subsidiary_id` (任意)。応答 200: `profiles[]`。並びは表示名、利用者 ID。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`platform`、`platform_user_id` | 文字列 | `platform` は `discord` / `slack` |
| `subsidiary_id` | 文字列か null | null は本社 |
| `display_name`、`skill_level`、`role_title`、`activities`、`notes` | 文字列 | 無ければ空 |
| `github_url`、`portfolio_url`、`assessed_level`、`assessment_strengths`、`assessment_concerns`、`assessment_ai_assistance`、`assessment_basis`、`assessment_source` | 文字列 | TS 版が書いた値。C++ 版の口では書けない |
| `assessed_at` | 整数か null | 同上 |
| `created_at`、`updated_at` | 整数 | |

| 入力・状況 | 期待結果 |
|---|---|
| 本社 | `subsidiary_id` が null の行だけ (テスト済み: `org_registry_test.cpp`) |
| 外の番地から | 403 (同上) |

## requester-profiles.put

| 項目 | 内容 |
|---|---|
| 目的 | 依頼者のメモを作る、直す |
| 口 | `PUT /v1/requester-profiles` |
| 認証と認可 | 管理 |
| 副作用 | (会社、platform、利用者 ID) の組で 1 行を作るか直す |

要求 (厳密):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `platform` | 列挙 | 必須 | `discord` / `slack` |
| `platform_user_id` | 文字列 | 必須 | 英数字と `_` `-` の 1〜64 字 |
| `subsidiary_id` | 文字列か null | 任意 | 1〜120 文字。既定は null。**会社があるかは確かめない** |
| `display_name` / `skill_level` / `role_title` | 文字列 | 任意 | 100 / 200 / 200 文字まで |
| `activities` / `notes` | 文字列 | 任意 | 4000 / 8000 文字まで |

応答 200: `profile`。作ったか直したかは区別しない。エラー: 400 `invalid_profile`。
状態: 省いた項目は今の値のまま。同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| `notes` だけを渡して直す | 200。ほかの項目は残る (テスト済み: `org_registry_test.cpp`) |
| 知らない鍵 | 400 (同上) |

## requester-profiles.delete

| 項目 | 内容 |
|---|---|
| 目的 | 依頼者のメモを消す |
| 口 | `DELETE /v1/requester-profiles/:id` |
| 認証と認可 | 管理 |
| 副作用 | 1 行を消す。元に戻せない |

応答 200: `ok: true`。エラー: 404 `profile_not_found`。
状態: 結果が不明なら送り直してよい。404 は、もう無いという意味。

| 入力・状況 | 期待結果 |
|---|---|
| 2 回続けて消す | 1 回目 200、2 回目 404 (テスト済み: `org_registry_test.cpp`) |

## subsidiaries.list

| 項目 | 内容 |
|---|---|
| 目的 | 画面が子会社の一覧を出す |
| 口 | `GET /v1/subsidiaries` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求は無い。応答 200: `subsidiaries[]`。並びは名前。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`name`、`display_name`、`description`、`guard_model`、`guard_scope` | 文字列 | |
| `platform` / `mode` | 列挙 | `discord` / `slack`、`subsidiary` / `desk` |
| `enabled` | 真偽 | |
| `running` | 真偽 | いつも `false`。C++ 版は子会社の Bot を動かさない |
| `guild_id`、`application_id`、`channel_id`、`home_cwd`、`default_team_id` | 文字列か null | |
| `bot_token_set`、`app_token_set` | 真偽 | トークンの値は返さない |
| `projects`、`deploy_notify_projects` | 文字列の配列 | |
| `deploy_notify` | `{subsidiary_id, kind, target, enabled}[]` | `kind` は `discord` / `slack` / `subsidiary-channel` |
| `created_at`、`updated_at` | 整数 | |
| `delegations` | 委託の写しの配列 | 読めない `input_schema` は空の配列。TS 版の表が無ければ空 |
| `lock_count` / `requests_24h` | 整数 / `{allow, deny}` | この 2 つは一覧だけ |

| 入力・状況 | 期待結果 |
|---|---|
| トークンを保存した子会社 | `bot_token_set: true`。値は出ない (テスト済み: `org_registry_test.cpp`) |

## subsidiaries.get

| 項目 | 内容 |
|---|---|
| 目的 | 子会社 1 件の設定・締め出し・依頼・チームをまとめて読む |
| 口 | `GET /v1/subsidiaries/:id` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

応答 200: `subsidiary` (一覧の 1 件から `delegations`・`lock_count`・`requests_24h` を除いた形)、`delegations[]`、`locks[]`、`requests[]` (新しい 50 件。依頼の本文を含む)、`teams[]`。
`teams` の設定が読めなければ `settings: {}` になり、[`teams.list`](#teamslist) と違って失敗しない。

エラー: 404 `not_found`。一覧を読み直す。

| 入力・状況 | 期待結果 |
|---|---|
| ある子会社 | 200 (テスト済み: `org_registry_test.cpp`) |
| 無い子会社 | 404 (同上) |

## subsidiaries.create

| 項目 | 内容 |
|---|---|
| 目的 | 子会社を登録する |
| 口 | `POST /v1/subsidiaries` |
| 認証と認可 | 管理 |
| 副作用 | 子会社と関係プロジェクトを書く。トークンは暗号化して持つ |

要求 (緩い):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` | 文字列 | 必須 | 1〜120 文字。`^[a-z][a-z0-9_-]{0,63}$` でなければ、断らずに作り直す |
| `display_name` / `description` / `guard_scope` / `guard_model` | 文字列 | 任意 | 120 / 2000 / 8000 / 64 文字まで。`guard_model` の既定は `sonnet` |
| `platform` / `mode` / `enabled` | 列挙 / 列挙 / 真偽 | 任意 | 既定は `discord`、`subsidiary`、`false` |
| `guild_id`、`application_id`、`channel_id` | 文字列か null | 任意 | 64 文字まで。数字かは見ない |
| `bot_token`、`app_token` | 文字列か null | 任意 | 200 文字まで。空と null は「無し」 |
| `projects` | 文字列の配列 | 任意 | 1〜120 文字、200 件まで |

応答 201: `subsidiary`、`name_normalized` (名前を直したか)、`name_source` (`raw` / `slug` / `random`)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | 形が違う | 直す |
| `default_team_must_be_assigned_after_create` | 400 | `default_team_id` を渡した | 作った後に直す口で渡す |
| `name_taken` | 409 | 正しい形の名前が重なる | 名前を変える |
| `secret_key_unavailable` | 503 | トークンを渡したが、暗号の鍵が無い | 鍵を設定する |

状態: 結果が不明なら一覧で確かめる。正しい形の名前なら送り直しは 409 で止まる。**直される名前 (日本語など) を送り直すと、`-2` の付いた 2 件目ができる。** 関係プロジェクトは別に書くので、途中で落ちると子会社だけが残る。

| 入力・状況 | 期待結果 |
|---|---|
| `G Lab!!`、続けて `G Lab` | `g-lab`、`g-lab-2` (テスト済み: `org_registry_test.cpp`) |
| `name` だけ | 201、`enabled: false` (同上) |

## subsidiaries.update

| 項目 | 内容 |
|---|---|
| 目的 | 子会社の設定を直す |
| 口 | `PATCH /v1/subsidiaries/:id` |
| 認証と認可 | 管理 |
| 副作用 | 渡した項目を書き換える。`projects` は丸ごと置き換わる |

要求 (緩い): [`subsidiaries.create`](#subsidiariescreate) の `name` 以外に、`default_team_id` (その子会社のチームか null)。`name` は**黙って捨てる**。トークンに空か null を渡すと消え、省くと残る。
応答 200: `subsidiary`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | 形が違う | 直す |
| `default_team_not_owned_by_subsidiary` | 400 | その子会社のチームでない | 選び直す |
| `not_found` | 404 | 無い | 一覧を読み直す |
| `secret_key_unavailable` | 503 | 作るときと同じ | 同じ |

状態: 同じ本文は送り直してよい。関係プロジェクトを先に、設定を後に、別々に書く。

| 入力・状況 | 期待結果 |
|---|---|
| `{"bot_token": null}` | 200、`bot_token_set: false` (テスト済み: `org_registry_test.cpp`) |
| `{"name": "x"}` だけ | 200。名前は変わらない (同上) |

## subsidiaries.delete

| 項目 | 内容 |
|---|---|
| 目的 | 子会社を消す |
| 口 | `DELETE /v1/subsidiaries/:id` |
| 認証と認可 | 管理 |
| 副作用 | 子会社と、その委託・締め出し・依頼の記録・関係プロジェクト・配備の知らせ先を消す。元に戻せない。**部署・依頼者メモ・運用ルールは残る** |

応答 200: `ok: true`。エラー: 404 `not_found`、409 `subsidiary_has_teams` (先にチームを移す口は無く、DB で外す)。
状態: 結果が不明なら送り直してよい。404 は、もう無いという意味。

| 入力・状況 | 期待結果 |
|---|---|
| チームがある | 409 (テスト済み: `org_registry_test.cpp`) |
| 無い子会社 | 404 (同上) |

## subsidiaries.set-deploy-notify と subsidiaries.set-deploy-projects

| 項目 | 内容 |
|---|---|
| 目的 | 配備の知らせ先と、知らせるプロジェクトを置き換える |
| 口 | `PUT /v1/subsidiaries/:id/deploy-notify`、`PUT /v1/subsidiaries/:id/deploy-notify-projects` |
| 認証と認可 | 管理 |
| 副作用 | 今の一覧を丸ごと置き換える。空の配列で全部を外す |

要求: `deploy-notify` の本文は配列そのもの (50 件まで)。1 件は厳密で、`kind` (`discord` / `slack` / `subsidiary-channel`、必須)、`target` (200 文字まで、必須。空も可)、`enabled` (既定 `true`)。
`deploy-notify-projects` は厳密で、`projects` (1〜120 文字、200 件まで、必須)。重なりは大小を無視して 1 つにする。

応答 200: `deploy_notify[]`、`deploy_notify_projects[]`。書いた後の一覧。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_deploy_notify`、`invalid_deploy_notify_projects` | 400 | 形が違う | 直す |
| `not_found` | 404 | 子会社が無い | 一覧を読み直す |
| `internal_error` | 500 | `deploy-notify` に、`kind` と `target` の同じ組が 2 つある。何も変わらない | 重なりを除く |

状態: 同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 大小だけ違う名前を含む `projects` | 1 つにまとまり、名前の順で返る (テスト済み: `org_registry_test.cpp`) |
| `deploy-notify` に object | 400 (同上) |

## subsidiaries.requests

| 項目 | 内容 |
|---|---|
| 目的 | 子会社の Bot が受けた依頼の記録を読む。TS 版が書いた分だけで、C++ 版は足さない |
| 口 | `GET /v1/subsidiaries/:id/requests` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

要求 (query): `limit` (1〜500。範囲の外は端に丸め、読めなければ 100)。

応答 200: `requests[]`、新しい順。項目は `id`、`subsidiary_id`、`platform`、`platform_user_id`、`user_label`、`instruction`、`decision` (`allow` / `deny`)、`reason`、`violations_json` (文字列)、`matched_call_name` と `run_id` (null あり)、`locked` (0 / 1)、`guard_model`、`guard_raw`、`created_at`。

エラー: 404 `not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| 記録が無い | 200、空の配列 (テスト済み: `org_registry_test.cpp`) |
| 無い子会社 | 404 (同上) |

## subsidiaries.locks、subsidiaries.lock、subsidiaries.unlock

| 項目 | 内容 |
|---|---|
| 目的 | 子会社の Bot へ依頼できない人を読む、足す、外す |
| 口 | `GET /v1/subsidiaries/:id/locks`、`POST` 同じ path、`DELETE /v1/subsidiaries/:id/locks/:platform/:userId` |
| 認証と認可 | 読むのは閲覧、書くのは管理 |
| 副作用 | 締め出しの行を足す・上書きする・消す |

`POST` の要求 (緩い): `platform` (`discord` / `slack`、必須)、`platform_user_id` (64 文字まで、必須。空も通る)、`user_label` (120 文字まで)、`reason` (2000 文字まで)。

応答 200: `GET` は `locks:{id, subsidiary_id, platform, platform_user_id, user_label, reason, locked_at}[]`。`POST` は `ok: true` と `locks[]`。`DELETE` は `ok` だけで、**消す行が無くても、子会社が無くても、200 の `ok: false`**。

エラー: `GET` と `POST` は 404 `not_found`、`POST` は 400 `invalid_body`。

状態: 同じ人をもう一度足すと、名前と理由と時刻を上書きする (省いた欄は空になる)。どれも送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ人を 2 回外す | `ok: true`、次に `ok: false` (テスト済み: `org_registry_test.cpp`) |

## subsidiaries.start、subsidiaries.stop、subsidiaries.restart

| 項目 | 内容 |
|---|---|
| 目的 | TS 版の画面のボタンのために残した口。C++ 版は子会社の Bot を動かさない |
| 口 | `POST /v1/subsidiaries/:id/start`、`/stop`、`/restart` |
| 認証と認可 | 管理 |
| 副作用 | なし |

応答はいつも 200。`stop` は `{ok: true, status: "already_stopped"}`。`start` と `restart` は `{ok: false, status: "error", error: <文>}` で、子会社が無いときも同じ形で文だけが違う。成功かは `ok` で見る。

| 入力・状況 | 期待結果 |
|---|---|
| `start` | 200、`ok: false` |

## subsidiaries.discord-channels

| 項目 | 内容 |
|---|---|
| 目的 | 子会社の Discord サーバーのチャンネルを、本社の Bot で読む |
| 口 | `GET /v1/subsidiaries/:id/discord/channels` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

応答 200: `channels:{id, name, type:整数, parent_id:文字列か null}[]`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `not_found` | 404 | 子会社が無い | 一覧を読み直す |
| `guild_id_not_set`、`invalid_guild_id` | 400 | サーバーの ID が無い、17〜20 桁でない | 子会社の設定を直す |
| `discord_read_unavailable` | 503 | 本社の Discord の設定が無い | 設定する |
| `discord_api_error` | 502 | Discord が断った、答えない。元の status は返らない | 本社の Bot がサーバーに居るか見る |

| 入力・状況 | 期待結果 |
|---|---|
| 正しい子会社 | 200 (テスト済み: `org_registry_test.cpp`) |
| Discord が 500 | 502 (同上) |

## subsidiaries.discord-messages

| 項目 | 内容 |
|---|---|
| 目的 | 子会社のチャンネルの最近の投稿を読む |
| 口 | `GET /v1/subsidiaries/:id/discord/channels/:channelId/messages` |
| 認証と認可 | 閲覧。その子会社のサーバーのチャンネルかを毎回確かめる |
| 副作用 | なし |

要求 (query): `limit` (1〜100、既定 50。範囲の外は端に丸める)、`before` (17〜20 桁の投稿の ID)。

応答 200: `messages[]`、**古い順**。項目は `id`、`author_id`、`author_name`、`bot:真偽`、`ts` (Discord の時刻の文字列)、`content`、`attachment_count:整数`。

エラー: [`subsidiaries.discord-channels`](#subsidiariesdiscord-channels) と同じ物に、400 `invalid_discord_id` (チャンネルか `before` か、サーバーの ID の形)、403 `channel_not_in_subsidiary_guild` を足す。

| 入力・状況 | 期待結果 |
|---|---|
| ほかのサーバーのチャンネル | 403。投稿は読まない (テスト済み: `org_registry_test.cpp`) |
| `limit=500` | 100 件で読む (同上) |

## teams.staff

| 項目 | 内容 |
|---|---|
| 目的 | 社員名簿と、役職でできることの凡例を読む |
| 口 | `GET /v1/staff` |
| 認証と認可 | **閲覧**。鍵は `teams:read` |
| 副作用 | なし |

要求 (query): `platform` (`discord` / `slack`、任意)。ほかの値は 400 `invalid_platform`。

応答 200:

| 項目 | 型 | 内容 |
|---|---|---|
| `members` | 配列 | `platform`、`platform_user_id`、`display_name`、`profile_name`、`role` (`staff` / `manager` / `executive`)、`note`、`first_seen_at`、`last_seen_at`、`updated_at`。最後に見た順 |
| `counts` | `{discord, slack}` | それぞれ `{staff, manager, executive}` の数。`platform` で絞っても全体の数 |
| `has_executive` | 真偽 | 執行役員が 1 人でも居るか |
| `roles` / `capabilities` | 配列 | 凡例。`{role, label, capabilities[]}`、`{capability, label, min_role, min_role_label, owner_only}` |

エラー: 400 `invalid_platform`、503 `staff_unavailable` (DB が無い)。知らない path と method は 404 `not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| この機械から | 200 (テスト済み: `staff_test.cpp`) |
| `platform=irc` | 400 (同上) |

## staff.create

| 項目 | 内容 |
|---|---|
| 目的 | まだ発言していない人に、先に役職を付ける |
| 口 | `POST /v1/staff` |
| 認証と認可 | 管理。書く旗は無く、トークンがあれば書ける |
| 副作用 | 名簿の行を作るか直す。Discord の人なら、チームの「管理」の面を見られる人を後から合わせる |

要求 (緩い): `platform` (必須)、`platform_user_id` (前後の空白を除いて 1〜64 文字、必須)、`role` (必須)、`display_name` と `profile_name` (200 文字まで)、`note` (2000 文字まで)。

応答 201: `member`。**すでに居る人でも 201 で、役職を上書きする。** 空の名前では今の名前を消さず、省いた `note` は残る。

エラー: 400 `invalid_body`、400 `invalid_user_id`、503 `staff_unavailable`。
状態: 同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| `"  user-1 "` | `user-1` で登録 (テスト済み: `staff_test.cpp`) |
| トークン無し | 401 (同上) |

## staff.update

| 項目 | 内容 |
|---|---|
| 目的 | 役職かメモを直す |
| 口 | `PATCH /v1/staff/:platform/:userId` |
| 認証と認可 | 管理 |
| 副作用 | 1 行を直す。`role` を渡したときだけ、「管理」の面を合わせ直す |

要求 (緩い): `role`、`note` (2000 文字まで)。どちらかは要る。応答 200: `member`。

エラー: 400 `invalid_platform`、400 `invalid_body` (`role or note is required` を含む)、404 `not_found`。
状態: 同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| `{"note": "…"}` | 200。面の合わせ直しは起きない (テスト済み: `staff_test.cpp`) |
| 名簿に無い人 | 404 (同上) |

## staff.delete

| 項目 | 内容 |
|---|---|
| 目的 | 名簿から外す。その人が次に発言すると `staff` として戻る |
| 口 | `DELETE /v1/staff/:platform/:userId` |
| 認証と認可 | 管理 |
| 副作用 | 1 行を消し、「管理」の面を合わせ直す |

応答 200: `{ok: true}`。名簿に居なければ **404 で `{ok: false}`** (`error` は無い)。400 `invalid_platform`。
状態: 送り直してよい。404 は、もう居ないという意味。

| 入力・状況 | 期待結果 |
|---|---|
| 2 回続けて消す | 200、404 (テスト済み: `staff_test.cpp`) |

## projects.list

| 項目 | 内容 |
|---|---|
| 目的 | プロジェクトのコードと名前を引く |
| 口 | `GET /v1/project-codes` |
| 認証と認可 | 入口。鍵は `projects:read` |
| 副作用 | なし |

応答 200:

| 項目 | 型 | 内容 |
|---|---|---|
| `source` | `concordia-db` | |
| `project_codes` | 配列 | `code`、`project`、`repo_path`、`domain_review`・`ddd_enabled`・`contract_enabled`・`tests_required`・`ontime_tests_required`・`conflux_flow` (真偽)、`deploy_notify:{kind: discord / slack / cc-channel, target}[]`、`revisor_workflow` (`revisor` / `github` / null) |
| `categories` | 配列 | `{name: "Concordia registry", entries: [code, project][]}`。登録が無ければ空 |

`repo_origin` は入れない。エラー: 503 `project_codes_unavailable`、500 `project_codes_unreadable`。この path の下で GET 以外の知らない口は 404 (書く口の側が答える)。

| 入力・状況 | 期待結果 |
|---|---|
| 登録あり・なし | TS 版と同じ形 (テスト済み: `projects_test.cpp`) |
| Anatomia (1.5 秒で切る) | `projects` か `codes` の `name` を読むので、今の形では 1 件も読めない |

## projects.origin

| 項目 | 内容 |
|---|---|
| 目的 | Revisor の番人 (Praesidium) が、コードの登録元を確かめる |
| 口 | `GET /v1/project-codes/:code/origin` |
| 認証と認可 | 入口。鍵は `projects:read` |
| 副作用 | なし |

要求: `:code` は英字で始まる英数字と `-` の 1〜32 字。大小を区別する。

応答 200: `code`、`repo_origin` (GitHub の URL。無いか、GitHub の URL として読めなければ null)。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_project_code` | 400 | 形が違う | 直す |
| `project_code_not_found` | 404 | 登録が無い | 登録する |

Revisor は 3 秒で切り、400 と 404 を「登録が無い」、ほかの失敗を「確かめられない」とする。

| 入力・状況 | 期待結果 |
|---|---|
| ある code・無い code・形の違う code | 200 / 404 / 400 (テスト済み: `projects_test.cpp`) |

## projects.admin-list

| 項目 | 内容 |
|---|---|
| 目的 | 管理画面と Actio の同期が、登録の全部の項目を読む |
| 口 | `GET /v1/project-codes/admin` |
| 認証と認可 | **閲覧** |
| 副作用 | Revisor の登録の写しが古ければ裏で取り直す。`CONCORDIA_PROJECT_CODES_WRITE=1` なら、食い違う `revisor_workflow` を直す |

応答 200:

| 項目 | 型 | 内容 |
|---|---|---|
| `entries` | 配列 | [`projects.update`](#projectsupdate) の `project_code` の項目に、`added_by`、`updated_at`、`github_issue_workflow`、`public_issues`、`renamed_from:文字列[]`、`teams:{id, name}[]`、`subsidiaries:{id, name}[]`、`revisor:{registered, workflow}` か null を足した物 |
| `teams` / `subsidiaries` | 配列 | 選択肢。`teams` は表の行そのまま (`settings_json`、`rules_text` を含む)。組織の登録簿が無ければ、どちらも空 |
| `revisor_available` | 真偽 | `false` なら、`entries` の `revisor` は null で `revisor_workflow` は保存した値 |

Revisor の写しは 30 秒で取り直し、5 分より古ければ使わない。写しが無いときに待つのは 50 ミリ秒まで。作業の列で答えるので、列が詰まれば待つ。
エラー: [`projects.list`](#projectslist) と同じ。

| 入力・状況 | 期待結果 |
|---|---|
| Revisor が止まっている | 200、`revisor_available: false` (テスト済み: `project_codes_write_test.cpp`) |
| Actio の同期 (10 秒で切る) | `code`、`project`、`teams[].id`、`renamed_from` を使う。1 件でも形が崩れると全体を捨てる |

## projects.register

| 項目 | 内容 |
|---|---|
| 目的 | プロジェクトのコードを登録する。Discord の `/project-code add` も同じ中身を使う |
| 口 | `POST /v1/project-codes` |
| 認証と認可 | 管理 |
| 副作用 | 1 行を足す。新しく GitHub の登録ができたら、最初の push で知らせるために控える |
| `retainMs` / `durable` / `cancel` | 600000 / `true` (登録の行) / `none` |

要求 (厳密):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `code` | 文字列 | 必須 | 英字で始まる英数字と `-` の 1〜32 字 |
| `repo_path` | 文字列 | 必須 | 1〜1000 文字。作業の根の中の git。リポジトリの根へ直す |
| `project` | 文字列 | 任意 | プロジェクト名の形。省くとフォルダの名前 |
| `repo_origin` | 文字列 | 任意 | 資格の無い GitHub の URL。省くと git の origin |
| `added_by` | 文字列 | 任意 | 1〜200 文字。既定は `api` |

チェーンの形: `register` → `inspect-repo` → `save`。深さ 2、単位は最大 3。並列は無い。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `inspect-repo` | - | 必須 | `repo_path, repo_origin` | `repository-outside-workspace`、`invalid-git-repository` (不可) | git を 3 回 | 上限 15 秒 (1 回 5 秒) |
| `save` | `inspect-repo` | 必須 | `project_code, created, warnings` | `project-code-conflict` (不可) | 自分 | 上限 5 秒 |

応答 (今): 新しければ 201、同じ登録が既にあれば 200。`project_code` ([`projects.list`](#projectslist) の 1 件)、`created:真偽`、`warnings:{kind: "case_collision", code, conflicts_with[]}[]`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_project_code` | 400 | 形が違う | 直す |
| `repository_outside_workspace` / `invalid_git_repository` | 400 | 作業の根の外 / git でない、枝の名前が無い、git が 5 秒で答えない | 道か枝を直す |
| `project_code_conflict` | 409 | `field` (`code` / `project` / `repo_path` / `repo_origin`) が別の登録と重なる | 今の登録を見る |

状態: 同じ本文は送り直してよい (200、`created: false`)。

| 入力・状況 | 期待結果 |
|---|---|
| 新しい code / 同じ登録をもう一度 | 201 / 200 (テスト済み: `project_codes_write_test.cpp`) |
| 根の中のリンクが外を指す | 400 `repository_outside_workspace` (同上) |
| git が遅い | 直した後は 1 秒で `pending`、終わりは push |

## projects.update

| 項目 | 内容 |
|---|---|
| 目的 | 登録の一部を直す。`code` を変えると改名として残る |
| 口 | `PATCH /v1/project-codes/:code` |
| 認証と認可 | 管理 |
| 副作用 | 登録の行、改名の履歴、チームと子会社の割り当ての引っ越し |

要求 (厳密)。すべて任意:

| 項目 | 型 | 値域 |
|---|---|---|
| `code`、`project`、`repo_path`、`repo_origin` | 文字列 | 登録と同じ。`repo_origin: null` は消し、**チームの割り当ても外れる** |
| `domain_review`、`ddd_enabled`、`contract_enabled`、`tests_required`、`ontime_tests_required`、`conflux_flow` | 真偽 | |
| `deploy_notify` | 配列 | `{kind: discord / slack / cc-channel, target: 200 文字まで}`、50 件まで |
| `deploy_notification`、`release_notification` | object | `enabled`、`hq` (真偽)、`subsidiary_scope` (`none` / `operating` / `all` / `selected`)、`subsidiary_ids` (200 件まで。`selected` のときだけ使う) |

`repo_path` を渡して `project` か `repo_origin` を省くと、フォルダの名前と git の origin で上書きする。

応答 200: `project_code` と `warnings`。`project_code` は [`projects.list`](#projectslist) の項目に、`repo_origin` (null あり) と 2 つの `*_notification` (`configured`、`enabled`、`hq`、`subsidiary_scope`、`subsidiary_ids`) を足した物。

エラー: 登録と同じ物に、404 `project_code_not_found`、404 `subsidiary_not_found`、503 `subsidiary_registry_unavailable` (`selected` の子会社を確かめられない)、500 `internal_error` を足す。
状態: 登録を先に、割り当てを後に、別々に書く。500 の後は読み直す。`code` を変えた後の送り直しは 404 になる。

| 入力・状況 | 期待結果 |
|---|---|
| `{"code": "Cx"}` | 200。`renamed_from` に残る (テスト済み: `project_codes_write_test.cpp`) |
| 別の登録と同じ名前 | 409 (同上) |

## projects.delete

| 項目 | 内容 |
|---|---|
| 目的 | 登録を消す |
| 口 | `DELETE /v1/project-codes/:code` |
| 認証と認可 | 管理 |
| 副作用 | 登録と、チームと子会社の割り当てを消す。リポジトリと Revisor の登録は残る |

応答 200: `ok: true`。エラー: 404 `project_code_not_found`。
状態: 送り直してよい。404 は、もう無いという意味。

| 入力・状況 | 期待結果 |
|---|---|
| 2 回続けて消す | 200、404 (テスト済み: `project_codes_write_test.cpp`) |

## projects.set-teams と projects.set-subsidiaries

| 項目 | 内容 |
|---|---|
| 目的 | プロジェクトの所属チーム、関係会社を置き換える |
| 口 | `PUT /v1/project-codes/:code/team`、`PUT /v1/project-codes/:code/subsidiary` |
| 認証と認可 | 管理 |
| 副作用 | 割り当てを丸ごと置き換える。空の配列で全部を外す |

要求 (厳密): `team_ids` / `subsidiary_ids` (1〜200 文字、200 件まで、必須)。重なりは除く。
応答 200: `ok: true` と、書いた ID の並び。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_team_assignment`、`invalid_subsidiary_assignment` | 400 | 形が違う。`detail` は無い | 直す |
| `repo_origin_required_for_team` | 400 | 登録に GitHub の URL が無い | 先に URL を入れる |
| `project_code_not_found`、`team_not_found`、`subsidiary_not_found` | 404 | 無い。1 つでも無ければ何も書かない | 読み直す |
| `team_registry_unavailable`、`subsidiary_registry_unavailable` | 503 | 組織の登録簿が無い (ソロなど) | - |

状態: 同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| ソロ | 503 (テスト済み: `org_registry_test.cpp`) |
| 無いチームを含む | 404 (同上) |

## projects.set-issue-workflow と projects.set-public-issues

| 項目 | 内容 |
|---|---|
| 目的 | GitHub の Issue からの作業、公開の Issue 受付を入り切りする |
| 口 | `PUT /v1/project-codes/:code/github-issue-workflow`、`PUT /v1/project-codes/:code/public-issues` |
| 認証と認可 | 管理 |
| 副作用 | 登録の旗を 1 つ書く |

要求 (厳密): `enabled` (真偽、必須)。応答 200: `ok: true` と、`github_issue_workflow` か `public_issues` の書いた後の値。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_github_issue_workflow`、`invalid_public_issues` | 400 | 形が違う。`detail` は無い | 直す |
| `project_code_not_found` | 404 | 登録が無い | 読み直す |
| `repo_origin_required` | 409 | URL の無い登録で `github-issue-workflow` を入れた | URL を入れる |

状態: 同じ本文は送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| URL の無い登録で入れる | 409 (テスト済み: `project_codes_write_test.cpp`) |

## projects.revisor-tests

| 項目 | 内容 |
|---|---|
| 目的 | Revisor に登録したテストを読む。写しを使わず、毎回 Revisor に聞く |
| 口 | `GET /v1/project-codes/:code/revisor-tests` |
| 認証と認可 | **閲覧** |
| 副作用 | なし |

応答 200: `repository`、`test_cases:{name, command, args[], cwd, timeout_ms, kinds:文字列[] か null, runtime:真偽, always:真偽}[]`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `project_code_not_found` | 404 | 登録が無い | 読み直す |
| `revisor_not_registered` | 409 | Revisor に同じリポジトリが無い | Revisor に登録する |
| `revisor_unreachable` | 502 | 10 秒で答えない、断られた、1 件でも読めない行がある | Revisor を見る |
| `revisor_unavailable` | 503 | 組み立てていない | - |

| 入力・状況 | 期待結果 |
|---|---|
| 登録あり / Revisor が止まる | 200 / 502 (テスト済み: `project_codes_write_test.cpp`) |

## projects.set-revisor-workflow

| 項目 | 内容 |
|---|---|
| 目的 | Revisor の登録の進め方 (Revisor か GitHub か) を変える |
| 口 | `PUT /v1/project-codes/:code/revisor-workflow` |
| 認証と認可 | 管理 |
| 副作用 | Revisor の登録と、Concordia の写し |
| `retainMs` / `durable` / `cancel` | 600000 / `true` / `none` |

要求 (厳密): `workflow` (`revisor` / `github`、必須)。

チェーンの形: `read-record` → `save-record` → `mirror`。深さ 2、単位は最大 4 (根を含む)。並列は無い。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `read-record` | - | 必須 | `repository` | `revisor-unreachable` (可)、`revisor-not-registered` (不可) | `revisor` の `GET /v1/repositories` | 上限 10 秒 |
| `save-record` | `read-record` | 必須 | なし (送った値と同じ) | `revisor-update-failed` (可。書けたか不明のことがある) | `revisor` の `POST /v1/repositories` | 上限 10 秒 |
| `mirror` | `save-record` | 必須 | `workflow` | なし | 自分 | 上限 5 秒 |

応答 (今) 200: `ok: true`、`workflow`。
エラー: [`projects.revisor-tests`](#projectsrevisor-tests) と同じ物に、400 `invalid_revisor_workflow` (`detail` は無い)、502 `revisor_workflow_update_failed` を足す。

状態: 同じ本文は送り直してよい。Revisor に書けて写しで落ちたときは、次の [`projects.admin-list`](#projectsadmin-list) が直す。

| 入力・状況 | 期待結果 |
|---|---|
| 登録のあるプロジェクト | 200 (テスト済み: `project_codes_write_test.cpp`) |
| 書き込みで Revisor が失敗 | 502。`failed` の `save-record` (同上) |
| Revisor が遅い | 直した後は 1 秒で `pending`、終わりは push |

## projects.add-revisor-test と projects.remove-revisor-test

| 項目 | 内容 |
|---|---|
| 目的 | Revisor の登録テストを足す、消す |
| 口 | `POST /v1/project-codes/:code/revisor-tests`、`DELETE /v1/project-codes/:code/revisor-tests/:name` |
| 認証と認可 | 管理 |
| 副作用 | Revisor の登録。テストの全部を読み、1 件を変えて丸ごと書き戻す |
| `retainMs` / `durable` / `cancel` | 600000 / `true` / `none` |

`POST` の要求 (厳密):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` | 文字列 | 必須 | 1〜100 文字 |
| `command` | 文字列 | 必須 | 1〜260 文字。改行・NUL と `"` `&` `<` `>` `^` `%` `!` と縦棒は不可 |
| `args` | 文字列の配列 | 任意 | 64 件まで、1 つ 1000 文字まで。同じ字は不可 |
| `cwd` | 文字列 | 任意 | リポジトリの中の相対の道。既定 `.` |
| `timeout_ms` | 整数 | 任意 | 1000〜3600000。既定 600000 |
| `kinds` | 配列か null | 任意 | `code`、`docs`、`test`、`config`、`infra`、`asset`、`generated` から 1〜7 件 |
| `runtime`、`always` | 真偽 | 任意 | 既定 `false` |

チェーンの形は [`projects.set-revisor-workflow`](#projectsset-revisor-workflow) の `read-record` → `save-record` と同じで、`mirror` は無い。深さ 2、単位は最大 3。

応答 (今): 足すと 201、消すと 200。`ok: true` と、変えた後の `test_cases[]`。

| `error` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_revisor_test_case` | 400 | 形が違う | 直す |
| `revisor_test_case_exists` / `revisor_test_case_limit` | 409 | 名前が重なる / 32 件ある | 名前を変える / 減らす |
| `revisor_test_case_not_found` / `revisor_test_case_last` | 404 / 409 | 無い / 最後の 1 件は消せない | 読み直す / 先に足す |
| `revisor_test_cases_update_failed` | 502 | 書き戻しの失敗 | 一覧で確かめる |

ほかは [`projects.revisor-tests`](#projectsrevisor-tests) と同じ。

状態: 版の確かめが無いので、同時に 2 つ変えると、先の変更が消えることがある。502 と切断の後は一覧で確かめてから送り直す。

| 入力・状況 | 期待結果 |
|---|---|
| 足す / 同じ名前をもう一度 | 201 / 409 (テスト済み: `project_codes_write_test.cpp`) |
| 書き戻しで失敗 | 502 (同上) |

## private-channels.request

| 項目 | 内容 |
|---|---|
| 目的 | 決まった人だけが見える Discord のチャンネルを作り、最初の文を出す |
| 口 | `POST /v1/discord/private-channels` |
| 認証と認可 | 管理 |
| 副作用 | 台帳に 1 行。Bot が後から、カテゴリ、チャンネル、投稿を作る |
| 旗 | `CONCORDIA_PRIVATE_ROOMS=1`。無ければ 503 `private_channels_disabled`。組織モードは問わない |
| `retainMs` / `durable` / `cancel` | 期限なし (台帳) / `true` / `none` |

要求 (緩い):

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `name` | 文字列 | 必須 | Discord の形へ直す (小文字、空白は `-`、100 文字で切る)。直して空なら 400 |
| `key` | 文字列か null | 任意 | 1〜200 文字。同じ `key` は同じ行を返す |
| `viewer_user_ids` | 文字列の配列か null | 任意 | 17〜20 桁。省くと設定の管理者 |
| `text` | 文字列か null | 任意 | 2000 文字まで |
| `session_id` | 文字列 | 任意 | 200 文字で切る |

チェーンの形: `category` → `channel` → `first-post` (任意)。深さ 2、単位は最大 4。並列は無い。

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `category` | - | 必須 | なし (内部の ID) | `discord-failed` (不可。新しい `key` でやり直す) | Discord | 1 回の上限 45 秒 |
| `channel` | `category` | 必須 | `channel_id, url` | 同じ。作れたか不明なら `effect: unknown` | Discord | 同じ |
| `first-post`。`text` があるときだけ | `channel` | 必須 | なし | 同じ。チャンネルは残る | Discord | 同じ |

応答 (今): 新しければ 202、同じ `key` があれば 200。`id`、`status` (`pending` / `ready` / `failed`)、`channel_id`、`url` (`ready` のときだけ)、`error` (`failed` のときだけ)。ほかは null。

エラー: 400 `invalid_body`、`invalid_key`、`invalid_name`、`no_viewers`、`invalid_viewer_user_ids`、`invalid_text`。`detail` は無い。

状態:

| 今の状態 | もう一度送ると |
|---|---|
| `key` 無し | もう 1 つチャンネルができる |
| `pending`、`ready` | 同じ行を返す。中身の違いは見ない |
| `failed` | 同じ `failed` の行を返し、作り直さない。別の `key` で送る |

| 入力・状況 | 期待結果 |
|---|---|
| 正しい本文 | 202、しばらくして `ready` (テスト済み: `private_rooms_test.cpp`) |
| 旗が切 | 503 (同上) |
| 作る途中で Discord が断る | `failed` と理由。`GET` で読む |

## private-channels.get

| 項目 | 内容 |
|---|---|
| 目的 | 頼んだチャンネルの状態と場所を読む |
| 口 | `GET /v1/discord/private-channels/:id` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

応答 200: [`private-channels.request`](#private-channelsrequest) と同じ形。エラー: 404 `private_channel_not_found`、503 `private_channels_disabled`。
待ちに上限は無いので、読む側が `ready` か `failed` まで繰り返す。

| 入力・状況 | 期待結果 |
|---|---|
| 作り終えた | `status: ready` と `url` (テスト済み: `private_rooms_test.cpp`) |
| 旗が切 | 503 (テスト済み: `private_rooms_test.cpp`) |

## privacy.export

| 項目 | 内容 |
|---|---|
| 目的 | 本人の求めに応じて、その人の個人データを書き出す |
| 口 | `GET /v1/privacy/people/:platform/:userId` (HEAD は 404) |
| 認証と認可 | 管理。読むだけでもトークンが要る |
| 副作用 | なし。記録には platform だけが残る |
| 旗 | `CONCORDIA_PRIVACY=1`。無ければ、認証より先に 503 `privacy_disabled` |

要求: `:platform` は `discord` / `slack` / `github` / `cernere`。`:userId` は、`discord` と `slack` が英数字 1〜64、`github` が英数字と `-` の 1〜39、`cernere` が英数字と `.` `_` `:` `-` の 1〜128。

応答 200:

| 項目 | 型 | 内容 |
|---|---|---|
| `platform`、`platform_user_id`、`exported_at` | 文字列 | 時刻は ISO 8601 |
| `stores` | object | `staff_members` (discord・slack)、`team_discussion_messages` (discord)、`knowledge_search_requests` (slack)、`web_push_subscriptions` (cernere)。表が無ければ鍵ごと無い |
| `incomplete` | 文字列の配列 | 個人データがあるかもしれないが、この口が読まない保管庫。`cernere` では空 |

エラー: 400 `invalid_platform`、`invalid_user_id`、404 `not_found`。居ない人でも 200 で、中身が空になる。
**`incomplete` に無い保管庫もある** (子会社の締め出し、役職の付け外しの監査、報告用チャンネルの閲覧者など)。

| 入力・状況 | 期待結果 |
|---|---|
| 名簿に居る人 | 200 (テスト済み: `retention_test.cpp`) |
| トークン無し | 401 (同上) |

## privacy.erase

| 項目 | 内容 |
|---|---|
| 目的 | 本人の求めに応じて、その人の個人データを消す |
| 口 | `DELETE /v1/privacy/people/:platform/:userId` |
| 認証と認可・旗 | [`privacy.export`](#privacyexport) と同じ |
| 副作用 | 1 つの transaction で、名簿と Web Push の購読を消し、議論の投稿と検索の質問を伏せ、件数だけの実行記録を足す。元に戻せない |

要求 (緩い): `confirm` (必須)。`:userId` と同じ文字列。1〜64 文字なので、**65 文字以上の `cernere` の ID は消せない**。

応答 200: `ok: true`、`counts` (保管庫ごとの件数)、`retained` (いつも空)、`incomplete` (消していない保管庫)、`not_covered:{store, max_days:整数か null, note}[]` (WAL、複製、拠点、Discord と Slack の本体)。

エラー: 400 `confirm_mismatch` (`detail` は文)。ほかは [`privacy.export`](#privacyexport) と同じ。
状態: 何度送ってもよい。2 回目は 0 件。`ok: true` は「全部消えた」ではないので、`incomplete` と `not_covered` を必ず見る。

| 入力・状況 | 期待結果 |
|---|---|
| `confirm` が違う | 400。何も消さない (テスト済み: `retention_test.cpp`) |
| 正しい `confirm` | 200 と件数 (同上) |
