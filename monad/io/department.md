# 部署の設定 (`department`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#department`。Cc の画面でだけ開ける

受け取る値 (`#department?名前=値`): `id`

必須パーツ:

- `department-editor`: 1 つの部署の設定を、まとまりごとに直します。
- `department-base`: 名前・使い方・既定の部署を決めます。
- `department-launch`: セッションを起こす時の既定を決めます。
- `department-output`: 相談の場所に何を見せるかを決めます。
- `department-rules`: その部署だけのルールを書きます。

## 読む

### `departments.get`

部署 1 件の設定。段は `read`。使うパーツ: `department-editor`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `department.archived` | 真偽 | 必ず |
| `department.description` | 文字 | 必ず |
| `department.discord_forum_id` | 文字 (空あり) | 必ず |
| `department.id` | 文字 | 必ず |
| `department.is_default` | 真偽 | 必ず |
| `department.name` | 文字 | 必ず |
| `department.rules_text` | 文字 | 必ず |
| `department.settings` | 組 (空あり) | 必ず |
| `department.settings.audience` | `standard` `non-engineer` | 無い時がある |
| `department.settings.auto_check` | `on` `off` | 無い時がある |
| `department.settings.consult_roles` | 並び | 無い時がある |
| `department.settings.consult_tools` | `restricted` `all` | 無い時がある |
| `department.settings.launch` | 組 | 無い時がある |
| `department.settings.launch.model` | 文字 | 無い時がある |
| `department.settings.launch.project` | 文字 | 無い時がある |
| `department.settings.launch.provider` | 文字 | 無い時がある |
| `department.settings.launch.reasoning_effort` | 文字 | 無い時がある |
| `department.settings.launch.template` | 文字 | 無い時がある |
| `department.settings.output` | 組 | 無い時がある |
| `department.settings.output.context_usage` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.cost_report` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.inject_transcript` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.intermediate` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.session_end_report` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.session_info_card` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.status_card` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.thinking` | `inherit` `on` `off` | 無い時がある |
| `department.settings.output.working_post` | `inherit` `on` `off` | 無い時がある |
| `department.settings.private` | 組 | 無い時がある |
| `department.settings.private.approver_min_role` | `manager` `executive` | 無い時がある |
| `department.settings.private.enabled` | 真偽 | 無い時がある |
| `department.settings.projects` | 文字の並び | 無い時がある |
| `department.settings.startup_inject` | `full` `initial-only` | 無い時がある |
| `department.settings_error` | 文字 (空あり) | 必ず |
| `department.slug` | 文字 | 必ず |
| `department.sort_order` | 整数 | 必ず |
| `department.use_case_id` | 文字 (空あり) | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。
- `department_not_found`: 部署が見つかりません。

### `use-cases.list`

使い方 (部署のセッションが何をするか) の一覧。段は `read`。使うパーツ: `department-editor`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `use_cases` | 並び | 必ず |
| `use_cases[].format_name` | 文字 | 必ず |
| `use_cases[].id` | 文字 | 必ず |
| `use_cases[].name` | 文字 | 必ず |

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `departments.update`

部署の名前・設定・ルールを変える。settings は全部を入れ替える。段は `human`。使うパーツ: `department-base`、`department-launch`、`department-output`、`department-rules`、`department-talk`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 任意 | 入力欄「名前」 |
| `slug` | 文字、100 文字まで | 任意 | 入力欄「短い名前」 |
| `description` | 文字、2000 文字まで | 任意 | 入力欄「説明」 |
| `sort_order` | 整数、-1000000 から 1000000 | 任意 | 入力欄「並び順」 |
| `use_case_id` | 文字 (空あり)、120 文字まで | 任意 | 入力欄「使い方」 |
| `is_default` | 真偽 | 任意 | 入力欄「この会社の既定の部署にする」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.department.id}` |
| `settings` | 形の決まらない値 | 任意 | `{"launch":{"template":"{$state.template}","model":"{$state.model??$props.none.skip}","reasoning_effort":"{$state.effort??$props.none.skip}","project":"{$state.project??$props.none.skip}"},"projects":"{$props.department.settings.projects}","output":"{$props.department.settings.output}","private":"{$props.department.settings.private}","startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$props.department.settings.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":{"provider":"{$state.provider??$props.none.skip}","model":"{$state.model??$props.none.skip}","reasoning_effort":"{$state.effort??$props.none.skip}","project":"{$state.project??$props.none.skip}"},"projects":"{$props.department.settings.projects}","output":"{$props.department.settings.output}","private":"{$props.department.settings.private}","startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$props.department.settings.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":"{$props.department.settings.launch}","projects":"{$props.department.settings.projects}","output":{"thinking":"{$state.thinking}","status_card":"{$state.status_card}","session_info_card":"{$state.session_info_card}","cost_report":"{$state.cost_report}","intermediate":"{$state.intermediate}","inject_transcript":"{$state.inject_transcript}","context_usage":"{$state.context_usage}","session_end_report":"{$state.session_end_report}","working_post":"{$state.working_post}"},"private":"{$props.department.settings.private}","startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$props.department.settings.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":"{$props.department.settings.launch}","projects":"{$props.department.settings.projects}","output":{"thinking":"off","status_card":"{$state.status_card}","session_info_card":"{$state.session_info_card}","cost_report":"{$state.cost_report}","intermediate":"off","inject_transcript":"off","context_usage":"off","session_end_report":"{$state.session_end_report}","working_post":"{$state.working_post}"},"private":"{$props.department.settings.private}","startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$props.department.settings.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":"{$props.department.settings.launch}","projects":"{$props.department.settings.projects}","output":{"thinking":"on","status_card":"{$state.status_card}","session_info_card":"{$state.session_info_card}","cost_report":"{$state.cost_report}","intermediate":"on","inject_transcript":"on","context_usage":"on","session_end_report":"{$state.session_end_report}","working_post":"{$state.working_post}"},"private":"{$props.department.settings.private}","startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$props.department.settings.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":"{$props.department.settings.launch}","projects":"{$props.department.settings.projects}","output":"{$props.department.settings.output}","private":{"enabled":"{$props.department.settings.private.enabled}","approver_min_role":"{$state.approver}"},"startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$state.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":"{$props.department.settings.launch}","projects":"{$props.department.settings.projects}","output":"{$props.department.settings.output}","private":{"enabled":true,"approver_min_role":"{$state.approver}"},"startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$state.audience}","consult_roles":"{$props.department.settings.consult_roles}"}`、`{"launch":"{$props.department.settings.launch}","projects":"{$props.department.settings.projects}","output":"{$props.department.settings.output}","private":{"enabled":false,"approver_min_role":"{$state.approver}"},"startup_inject":"{$props.department.settings.startup_inject}","auto_check":"{$props.department.settings.auto_check}","consult_tools":"{$props.department.settings.consult_tools}","audience":"{$state.audience}","consult_roles":"{$props.department.settings.consult_roles}"}` |
| `rules_text` | 文字、50000 文字まで | 任意 | 入力欄「ルール」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_department`: 部署の中身の形が違います。短い名前、起動の既定、担当プロジェクトを確かめてください。
- `department_not_found`: 部署が見つかりません。
- `department_slug_taken`: その短い名前は、ほかの部署が使っています。
- `department_archived`: 廃止した部署は既定にできません。
- `department_projects_outside_subsidiary_scope`: 担当プロジェクトに、この子会社の関係プロジェクトでない物があります。
- `use_case_not_assignable`: その使い方は選べません。廃止した物かもしれません。

## 移る先

`#departments`、`/departments`
