# GitHub の Issue (`settings-issues`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

決まったラベルの付いた Issue を直し、審査を通してから PR を作ります。

開く所: `/ui#settings-issues`。Cc の画面でだけ開ける

必須パーツ:

- `issue-flow-settings`: どのラベルで始まるかを確かめます。
- `issue-webhook-secrets`: GitHub からの知らせを受け取れるようにします。
- `issue-trusted-people`: 承認なしで始めてよい人を決めます。

## 読む

### `issue-webhook.status`

GitHub の Issue から作業を始める設定。受け取りの秘密は、あるかどうかだけ。段は `read`。使うパーツ: `issue-flow-settings`、`issue-trusted-people`、`issue-webhook-secrets`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `actors` | 並び | 必ず |
| `actors[].display_login` | 文字 | 必ず |
| `actors[].last_issue_number` | 整数 | 必ず |
| `actors[].last_kind` | `labeler` `author` | 必ず |
| `actors[].last_repo` | 文字 | 必ず |
| `actors[].last_seen_at` | 時刻 (ミリ秒) | 必ず |
| `actors[].login` | 文字 | 必ず |
| `actors[].seen_count` | 整数 | 必ず |
| `base_branch` | 文字 | 必ず |
| `fix_call_name` | 文字 | 必ず |
| `label` | 文字 | 必ず |
| `poll_interval_min` | 整数 | 必ず |
| `projects[].code` | 文字 | 必ず |
| `projects[].project` | 文字 | 必ず |
| `projects[].repo_origin` | 文字 (空あり) | 必ず |
| `projects[].webhook_secret_set` | 真偽 | 必ず |
| `trusted_actors` | 文字の並び | 必ず |
| `webhook_secret_error` | 文字 (空あり) | 必ず |
| `webhook_secret_set` | 真偽 | 必ず |

1 件も無い時: 「まだ、だれも見ていません。対象のリポジトリの Issue にラベルが付くと残ります。」、「対象のプロジェクトはありません。プロジェクトの画面で入れます。」

### `settings.list`

設定の全項目と出所。秘密は、あるかどうかだけ。段は `read`。使うパーツ: `setting-list`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `sections` | 並び | 必ず |
| `sections[].description` | 文字 | 必ず |
| `sections[].id` | 文字 | 必ず |
| `sections[].label` | 文字 | 必ず |
| `sections[].settings[].defaultValue` | 形の決まらない値 | 必ず |
| `sections[].settings[].description` | 文字 | 必ず |
| `sections[].settings[].editable` | 真偽 | 必ず |
| `sections[].settings[].effectiveNote` | 文字 | 無い時がある |
| `sections[].settings[].envName` | 文字 (空あり) | 必ず |
| `sections[].settings[].key` | 文字 | 必ず |
| `sections[].settings[].kind` | `boolean` `integer` `string` `string-list` `enum` `secret` `json` | 必ず |
| `sections[].settings[].label` | 文字 | 必ず |
| `sections[].settings[].managedBy` | 文字 | 無い時がある |
| `sections[].settings[].set` | 真偽 | 無い時がある |
| `sections[].settings[].source` | `db` `env` `default` `none` | 必ず |
| `sections[].settings[].storedValue` | 形の決まらない値 | 無い時がある |
| `sections[].settings[].value` | 形の決まらない値 | 必ず |
| `sections[].settings[].value[].value` | 形の決まらない値 | 必ず |

1 件も無い時: 「当たる節はありません。」、「当たる項目はありません。」

## 行う

### `settings.set`

設定を変える。updates は {キー: 値}。段は `human`。行う前に確かめる。使うパーツ: `issue-trusted-people`、`setting-entries`、`setting-number`、`setting-switch`、`setting-text`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `updates` | 形の決まらない値 | 必須 | 入力欄「Discord bot を有効化」、`{"discord.enabled":"{$input.updates}"}`、入力欄「権限確認を Discord へ流す」、`{"discord.permission_requests_enabled":"{$input.updates}"}`、入力欄「メッセージ最適化」、`{"discord.message_optimization_enabled":"{$input.updates}"}`、入力欄「Slack bot を有効化」、`{"slack.enabled":"{$input.updates}"}`、入力欄「thinking をチャットへ流す」、`{"session.thinking_messages_enabled":"{$input.updates}"}`、入力欄「セッション秘密と本人印の検証を強制する」、`{"session.enforce_session_secret":"{$input.updates}"}`、入力欄「英語化したら日本語へ戻す」、`{"session.language_guard_enabled":"{$input.updates}"}`、入力欄「ゴールを止める質問に答える」、`{"session.goal_stop_question_guard_enabled":"{$input.updates}"}`、入力欄「管制セッションを動かす」、`{"session.control_session_enabled":"{$input.updates}"}`、入力欄「管制が子セッションを片付ける」、`{"session.control_session_reaper_enabled":"{$input.updates}"}`、入力欄「Cc 内の管制セッション本体を起動する」、`{"session.control_session_body_enabled":"{$input.updates}"}`、入力欄「依頼窓口で新しい依頼を受け付ける」、`{"desk.enabled":"{$input.updates}"}`、入力欄「管制カードの捌きを dots に頼む」、`{"control_cards.dots_triage_enabled":"{$input.updates}"}`、入力欄「動いているセッションを dots に定期報告する」、`{"control_session.dots_report_enabled":"{$input.updates}"}`、入力欄「委託 watchdog」、`{"delegation.watchdog_enabled":"{$input.updates}"}`、入力欄「終了済み run のプロセス残留を走査する」、`{"delegation.finished_run_scan_enabled":"{$input.updates}"}`、入力欄「残ったプロセスを自動停止する」、`{"delegation.finished_run_auto_reap":"{$input.updates}"}`、入力欄「リアクションワークフロー」、`{"workflow.reaction_enabled":"{$input.updates}"}`、入力欄「Cc ワークフロー」、`{"workflow.cc_enabled":"{$input.updates}"}`、入力欄「Revisor 自動提出」、`{"workflow.revisor_auto_submit_enabled":"{$input.updates}"}`、入力欄「AI プレイテスト感想を Tabula にも投稿する」、`{"playtest_notify.tabula_enabled":"{$input.updates}"}`、入力欄「Muse の試遊結果を中継する」、`{"playtest_notify.muse_relay_enabled":"{$input.updates}"}`、入力欄「チャット投稿をミュート」、`{"runtime.chat_muted":"{$input.updates}"}`、入力欄「rule engine を有効化」、`{"runtime.rules_enabled":"{$input.updates}"}`、入力欄「session-end 回収猶予 (秒)」、`{"session.reaper_session_end_grace_sec":"{$input.updates\|num}"}`、入力欄「起動の提案の有効期限 (日)」、`{"launch_proposals.expire_days":"{$input.updates\|num}"}`、入力欄「朝のまとめの配信時刻 (時)」、`{"launch_proposals.morning_digest_hour":"{$input.updates\|num}"}`、入力欄「dots への定期報告の間隔 (分)」、`{"control_session.dots_report_interval_minutes":"{$input.updates\|num}"}`、入力欄「委託の同時実行上限」、`{"delegation.max_concurrency":"{$input.updates\|num}"}`、入力欄「オートループの同時処理上限」、`{"delegation.auto_loop_max_concurrency":"{$input.updates\|num}"}`、入力欄「期限付き回帰テストの保持日数」、`{"delegation.auto_loop_regression_max_days":"{$input.updates\|num}"}`、入力欄「期限付き回帰テストの実行回数」、`{"delegation.auto_loop_regression_max_runs":"{$input.updates\|num}"}`、入力欄「watchdog の無応答判定 (秒)」、`{"delegation.watchdog_idle_sec":"{$input.updates\|num}"}`、入力欄「watchdog の最大 nudge 回数」、`{"delegation.watchdog_max_nudges":"{$input.updates\|num}"}`、入力欄「委託プロンプト未達の判定 (秒)」、`{"delegation.watchdog_unstarted_sec":"{$input.updates\|num}"}`、入力欄「残留とみなすまでの猶予 (秒)」、`{"delegation.finished_run_grace_sec":"{$input.updates\|num}"}`、入力欄「デイリーゴールの確認間隔 (分)」、`{"daily_goal.checkpoint_minutes":"{$input.updates\|num}"}`、入力欄「Notion 記事マップの深さの上限」、`{"services.notion_map_max_depth":"{$input.updates\|num}"}`、入力欄「Notion 記事マップの起点ごとのページ数の上限」、`{"services.notion_map_max_pages":"{$input.updates\|num}"}`、入力欄「Notion 記事マップのページごとの本文バイトの上限」、`{"services.notion_map_page_bytes":"{$input.updates\|num}"}`、入力欄「取りこぼしポーリング間隔 (分)」、`{"github.poll_interval_min":"{$input.updates\|num}"}`、入力欄「日次カイゼンの Cloud 投入上限」、`{"scheduler.kaizen_cloud_max_per_run":"{$input.updates\|num}"}`、入力欄「1 日のトークン予算」、`{"runtime.daily_token_budget":"{$input.updates\|num}"}`、入力欄「バグ報告の hotfix の 1 日の上限」、`{"bounty.hotfix_daily_limit":"{$input.updates\|num}"}`、入力欄「プライマリルート (旧キー)」、`{"workspace.primary_root":"{$input.updates}"}`、入力欄「GitHub Organization」、`{"workspace.github_org":"{$input.updates}"}`、入力欄「リリース通知チャンネル」、`{"discord.release_notify_channel_id":"{$input.updates}"}`、入力欄「AI プレイテスト通知チャンネル」、`{"discord.playtest_notify_channel_id":"{$input.updates}"}`、入力欄「デプロイ通知チャンネル」、`{"discord.deploy_notify_channel_id":"{$input.updates}"}`、入力欄「バグバウンティの権限者チャンネル」、`{"discord.bounty_authority_channel_id":"{$input.updates}"}`、入力欄「Guild ID」、`{"discord.guild_id":"{$input.updates}"}`、入力欄「Application ID」、`{"discord.application_id":"{$input.updates}"}`、入力欄「Hub チャンネル ID」、`{"slack.channel_id":"{$input.updates}"}`、入力欄「依頼窓口から起動するセッションの部署」、`{"desk.department_id":"{$input.updates}"}`、入力欄「請求書スキルのコマンド名」、`{"delegation.invoice_skill_command":"{$input.updates}"}`、入力欄「取引先の表示名」、`{"delegation.partner_display_name":"{$input.updates}"}`、入力欄「デイリーゴールの業務日の境界 (締切)」、`{"daily_goal.day_boundary":"{$input.updates}"}`、入力欄「デイリーゴールの通知時刻」、`{"daily_goal.reminder_time":"{$input.updates}"}`、入力欄「Tabula の接続先」、`{"services.tabula_url":"{$input.updates}"}`、入力欄「Voluptas の接続先」、`{"services.voluptas_url":"{$input.updates}"}`、入力欄「AI プレイテスト動画の Slack チャンネル」、`{"playtest_notify.slack_channel_id":"{$input.updates}"}`、入力欄「起動ラベル」、`{"github.issue_label":"{$input.updates}"}`、入力欄「GitHub PR の base」、`{"github.base_branch":"{$input.updates}"}`、入力欄「起動する委託テンプレ」、`{"github.fix_call_name":"{$input.updates}"}`、入力欄「Lictor dev パス」、`{"runtime.lictor_dev_path":"{$input.updates}"}`、入力欄「Lictor prod 実行ファイル」、`{"runtime.lictor_prod_exe":"{$input.updates}"}`、入力欄「メンション先ユーザ ID」、`{"runtime.mention_user_id":"{$input.updates}"}`、入力欄「Lictor 実行モード」、`{"runtime.lictor_mode":"{$input.updates}"}`、入力欄「ワークスペースルート」、`{"workspace.roots":"{$input.updates}"}`、入力欄「main 直 push 許可リスト」、`{"harness.main_push_allowlist":"{$input.updates}"}`、入力欄「強推論の実装モデル」、`{"harness.strong_impl_models":"{$input.updates}"}`、入力欄「巡回チャットの知識で公開とするプロジェクト」、`{"services.chat_knowledge_public_projects":"{$input.updates}"}`、入力欄「Notion 記事マップの起点ページ」、`{"services.notion_map_roots":"{$input.updates}"}`、入力欄「Notion 記事マップの除外語 (追加)」、`{"services.notion_map_exclude":"{$input.updates}"}`、入力欄「LINE webhook サービス」、`{"services.line_webhook_targets":"{$input.updates}"}`、入力欄「Discord チャット中継 転送先」、`{"services.discord_chat_relay_targets":"{$input.updates}"}`、入力欄「信頼実行者 (GitHub login)」、`{"github.trusted_actors":"{$input.updates}"}`、入力欄「見かけた人から選ぶ」、入力欄「残す人」 |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `rejected`: 入れた値が決まりに合わないので、何も保存していません。
- `admin_settings_disabled`: この Cc では、設定の書き込みを開いていません。
- `persistence_failed`: 保存できませんでした。Cc の記録を確かめてください。

### `issue-webhook.issue`

受け取りの秘密を作る。値はこの答えにだけ出る。段は `human`。行う前に確かめる。使うパーツ: `issue-webhook-secrets`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `repo` | 文字、200 文字まで | 任意 | `{repo_origin}` |

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `secret` | 文字 (空あり) | 必ず |

断り:

- `admin_settings_disabled`: この Cc では、設定の書き込みを開いていません。
- `secret_store_unavailable`: 秘密をしまう鍵がこの Cc に無いので、保存できません。

値は、この答えに 1 度だけ出る。画面は、行った人に見せるだけで、どこにも残さない。

### `issue-webhook.clear`

受け取りの秘密を消す。段は `human`。行う前に確かめる。使うパーツ: `issue-webhook-secrets`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `repo` | 文字、200 文字まで | 任意 | `{repo_origin}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `admin_settings_disabled`: この Cc では、設定の書き込みを開いていません。
- `secret_store_unavailable`: 秘密をしまう鍵がこの Cc に無いので、保存できません。

## 移る先

`#issue-runs`、`#settings`、`/settings`
