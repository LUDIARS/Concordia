# チームの設定とルール (`team-settings`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開く所: `/ui#team-settings`。Cc の画面でだけ開ける

受け取る値 (`#team-settings?名前=値`): `id`、`company`

必須パーツ:

- `team-editor`: チームの名前・リポジトリ・決まりを直します。
- `team-policy`: 審査・作業場所・公開の決まりを選びます。
- `team-rule-list`: AI の制止に使うルールを、チームの分だけ足します。

## 読む

### `teams.list`

チームの一覧。段は `read`。使うパーツ: `team-editor`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `subsidiary_id` | 文字、100 文字まで | 任意 | `{$props.company}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `teams[].id` | 文字 | 必ず |
| `teams[].name` | 文字 | 必ず |
| `teams[].repos` | 文字の並び | 必ず |
| `teams[].rules_text` | 文字 | 必ず |
| `teams[].settings.discord_member_tags` | 組 | 無い時がある |
| `teams[].settings.discord_role_names` | 文字の並び | 無い時がある |
| `teams[].settings.extra_channels` | 文字の並び | 無い時がある |
| `teams[].settings.pr_rules.base` | 文字 | 無い時がある |
| `teams[].settings.retire_empty_legacy_channels` | 真偽 | 無い時がある |
| `teams[].settings.revisor_lane` | `local` `github` | 無い時がある |
| `teams[].settings.test_policy` | `confirm-queue` `custos-unity` | 無い時がある |
| `teams[].settings.vibes_defaults` | 組 | 無い時がある |
| `teams[].settings.visibility` | `public` `private` | 無い時がある |
| `teams[].settings.worktree` | `allowed` `repo-root-only` | 無い時がある |
| `teams[].settings_error` | 文字 | 無い時がある |
| `teams[].slug` | 文字 | 必ず |

1 件も無い時: 「チームが見つかりません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `org_registry_unavailable`: この Cc では、組織の登録簿を読めません。

### `projects.settings`

プロジェクトごとの設定・所属・審査の登録と、選べるチームと子会社。段は `read`。使うパーツ: `team-editor`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `entries` | 並び | 必ず |
| `entries[].code` | 文字 | 必ず |
| `entries[].project` | 文字 | 必ず |
| `entries[].repo_origin` | 文字 (空あり) | 必ず |

断り:

- `project_codes_unavailable`: この Cc では、プロジェクトの登録簿を読めません。
- `project_codes_unreadable`: プロジェクトの登録簿が壊れていて読めません。

### `harness-rules.list`

共通ルールの全部 (無効の物も)。team_id・department_id を渡すと、全体の物とそこの物。段は `read`。使うパーツ: `team-rule-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `all` | `1` | 必須 | `1` |
| `team_id` | 文字、200 文字まで | 任意 | `{$props.id}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `rules[].builtin` | 真偽 | 必ず |
| `rules[].description` | 文字 | 必ず |
| `rules[].enabled` | 真偽 | 必ず |
| `rules[].id` | 文字 | 必ず |
| `rules[].kind` | `allow` `block` | 必ず |
| `rules[].sort_order` | 整数 | 必ず |
| `rules[].team_id` | 文字 (空あり) | 必ず |
| `rules[].title` | 文字 | 必ず |
| `rules[].updated_at` | 時刻 (ミリ秒) | 必ず |

1 件も無い時: 「このチームだけのルールはまだありません。」、「全体のルールはありません。」

断り:

- `loopback_only`: ログインした管理者だけが見られます。
- `dictionary_unavailable`: この Cc は、組織の辞書を開いていません。

## 行う

### `teams.update`

チームの名前・リポジトリ・決まりを変える。settings は全部を入れ替える。段は `human`。使うパーツ: `team-base`、`team-policy`、`team-rules-text`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `name` | 文字、100 文字まで | 任意 | 入力欄「名前」 |
| `repos` | 文字の並び | 任意 | 入力欄「持つリポジトリ」 |
| `id` | 文字、200 文字まで | 必須 | `{$props.team.id}` |
| `settings` | 形の決まらない値 | 任意 | `{"revisor_lane":"{$state.lane??$props.none.skip}","worktree":"{$state.place??$props.none.skip}","visibility":"{$state.open??$props.none.skip}","test_policy":"{$state.test??$props.none.skip}","pr_rules":{"base":"{$state.base}","push":"revisor"},"extra_channels":"{$props.team.settings.extra_channels}","discord_role_names":"{$props.team.settings.discord_role_names}","discord_member_tags":"{$props.team.settings.discord_member_tags}","vibes_defaults":"{$props.team.settings.vibes_defaults}","retire_empty_legacy_channels":"{$props.team.settings.retire_empty_legacy_channels}"}`、`{"revisor_lane":"{$state.lane??$props.none.skip}","worktree":"{$state.place??$props.none.skip}","visibility":"{$state.open??$props.none.skip}","test_policy":"{$state.test??$props.none.skip}","extra_channels":"{$props.team.settings.extra_channels}","discord_role_names":"{$props.team.settings.discord_role_names}","discord_member_tags":"{$props.team.settings.discord_member_tags}","vibes_defaults":"{$props.team.settings.vibes_defaults}","retire_empty_legacy_channels":"{$props.team.settings.retire_empty_legacy_channels}"}` |
| `rules_text` | 文字、50000 文字まで | 任意 | 入力欄「ルール」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `invalid_team`: チームの中身の形が違います。短い名前は小文字の英数字と - だけです。
- `not_found`: 見つかりません。

### `harness-rules.edit`

共通ルールを直す・有効と無効を切り替える。段は `human`。使うパーツ: `team-rule-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | `allow` `block` | 任意 | 入力欄「種類」 |
| `title` | 文字、120 文字まで | 任意 | 入力欄「題名」 |
| `description` | 文字、8000 文字まで | 任意 | 入力欄「ルール」 |
| `sort_order` | 整数、-1000000 から 1000000 | 任意 | 入力欄「並び」 |
| `id` | 文字、200 文字まで | 必須 | `{id}` |
| `enabled` | 真偽 | 任意 | `false`、`true` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。
- `not_found`: 見つかりません。

### `harness-rules.remove`

共通ルールを消す。初めからある物は消せない。段は `human`。行う前に確かめる。使うパーツ: `team-rule-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、200 文字まで | 必須 | `{id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `not_found`: 見つかりません。
- `builtin_cannot_delete`: 初めからある物は消せません。無効にしてください。

### `harness-rules.add`

共通ルールを足す。段は `human`。使うパーツ: `team-rule-list`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `kind` | `allow` `block` | 必須 | 入力欄「種類」 |
| `title` | 文字、120 文字まで | 任意 | 入力欄「題名」 |
| `description` | 文字、8000 文字まで | 必須 | 入力欄「ルール」 |
| `sort_order` | 整数、-1000000 から 1000000 | 任意 | 入力欄「並び」 |
| `team_id` | 文字 (空あり)、200 文字まで | 任意 | `{$props.id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_token_required`: 管理トークンが要ります。画面の上の「管理トークン」に入れてから、もう一度行ってください。
- `org_write_disabled`: この Cc では、組織の物を画面から直せません。設定で切ってあります。
- `secret_in_content`: 鍵やトークンのような文字が入っているので、保存しませんでした。消してから、もう一度送ってください。

## 移る先

`#team`、`#teams`、`/teams`
