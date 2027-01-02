# シーンごとの IN/OUT

<!-- node monad/tools/build.mjs が作る。手で直さない -->

シーンが、どの操作に何を渡し、答えのどの欄を使うか。宣言と操作の形から作る。同じ名前の `.json` は機械が読む物、`.md` は人が読む物で、中身は同じ。

| シーン | 題 | 読む | 行う | C++ に口が無い物 |
|---|---|---|---|---|
| [`agent-instructions`](agent-instructions.md) | 外部エージェントへの指令 | 1 | 0 | 1 |
| [`bounty`](bounty.md) | バグの報告 | 4 | 0 |  |
| [`bounty-events`](bounty-events.md) | 報告を集める企画 | 2 | 2 |  |
| [`bounty-report`](bounty-report.md) | バグの報告 1 件 | 1 | 4 |  |
| [`card`](card.md) | カード 1 件 | 1 | 2 |  |
| [`card-handling`](card-handling.md) | カードの担当と催促 | 1 | 2 |  |
| [`cards`](cards.md) | 判断カード | 1 | 1 |  |
| [`chat`](chat.md) | 会話 1 件 | 3 | 3 |  |
| [`chats`](chats.md) | 会話 | 3 | 1 |  |
| [`checksheet`](checksheet.md) | 確認チェックシート | 2 | 1 |  |
| [`chores`](chores.md) | 過去の雑務 | 1 | 1 | 2 |
| [`cloud-aws`](cloud-aws.md) | AWS での実行 | 4 | 5 | 8 |
| [`cloud-colab`](cloud-colab.md) | Colab での実行 | 3 | 4 | 6 |
| [`cloud-work`](cloud-work.md) | クラウドへの委託 | 4 | 4 | 7 |
| [`cost`](cost.md) | 使用量 | 6 | 0 | 3 |
| [`delegation-runs`](delegation-runs.md) | 委託の走行 | 2 | 1 | 3 |
| [`delegation-sites`](delegation-sites.md) | 拠点のパートタイマー | 2 | 2 | 3 |
| [`delegation-template`](delegation-template.md) | 委託のテンプレート 1 件 | 3 | 4 | 7 |
| [`delegation-templates`](delegation-templates.md) | 委託のテンプレート | 1 | 4 | 5 |
| [`department`](department.md) | 部署の設定 | 2 | 1 |  |
| [`departments`](departments.md) | 部署 | 3 | 3 |  |
| [`desk`](desk.md) | 依頼窓口 | 1 | 2 |  |
| [`desk-request`](desk-request.md) | 依頼 1 件 | 1 | 2 |  |
| [`dev-commands`](dev-commands.md) | 共通コマンド | 1 | 0 |  |
| [`dev-mcp-tools`](dev-mcp-tools.md) | 開発の道具 | 1 | 0 |  |
| [`dev-scripts`](dev-scripts.md) | スクリプト | 2 | 0 |  |
| [`device-keys`](device-keys.md) | 端末の鍵 | 1 | 2 |  |
| [`dictionary`](dictionary.md) | 組織の辞書 | 2 | 0 |  |
| [`dictionary-change`](dictionary-change.md) | 辞書を直す提案 1 件 | 1 | 2 |  |
| [`dictionary-changes`](dictionary-changes.md) | 辞書を直す提案 | 1 | 0 |  |
| [`dictionary-item`](dictionary-item.md) | 辞書の 1 件 | 2 | 1 |  |
| [`director`](director.md) | 案件 | 1 | 0 |  |
| [`director-case`](director-case.md) | 案件 1 件 | 1 | 0 |  |
| [`events`](events.md) | イベントログ | 1 | 0 |  |
| [`federation`](federation.md) | 拠点 | 1 | 2 |  |
| [`front-people`](front-people.md) | 個人の画面を使う人 | 1 | 1 |  |
| [`fronts`](fronts.md) | 個人の画面の承認 | 1 | 7 |  |
| [`guard-log`](guard-log.md) | AI の制止の記録 | 1 | 0 |  |
| [`harness-rules`](harness-rules.md) | 共通ルール | 1 | 3 |  |
| [`home`](home.md) | 管制 | 2 | 1 |  |
| [`hub-operate`](hub-operate.md) | 運用 | 0 | 0 |  |
| [`hub-org`](hub-org.md) | 組織 | 0 | 0 |  |
| [`hub-review`](hub-review.md) | 審査 | 0 | 0 |  |
| [`hub-rules`](hub-rules.md) | 決まりと設定 | 0 | 0 |  |
| [`hub-talk`](hub-talk.md) | 会話 | 0 | 0 |  |
| [`hub-work`](hub-work.md) | 仕事 | 0 | 0 |  |
| [`inbox`](inbox.md) | 未回答 | 1 | 2 | 3 |
| [`inject-manuals`](inject-manuals.md) | 作業の手引き | 1 | 1 |  |
| [`inject-source`](inject-source.md) | 差し込みの文 1 件 | 2 | 3 |  |
| [`inject-sources`](inject-sources.md) | 差し込みの文 | 1 | 0 |  |
| [`inject-version`](inject-version.md) | 差し込みの文の版 | 2 | 1 |  |
| [`issue-runs`](issue-runs.md) | Issue から始めた作業 | 1 | 3 |  |
| [`joins`](joins.md) | 接続の申請 | 1 | 3 |  |
| [`knowledge`](knowledge.md) | 取り込んだ記事 | 1 | 1 |  |
| [`knowledge-article`](knowledge-article.md) | 記事 1 件 | 1 | 4 |  |
| [`knowledge-channels`](knowledge-channels.md) | 記事を受ける場所 | 1 | 2 |  |
| [`library`](library.md) | メモリとスキルの整理 | 1 | 0 |  |
| [`library-file`](library-file.md) | メモリとスキルの中身 | 1 | 0 |  |
| [`library-place`](library-place.md) | 置き場の中 | 2 | 3 | 3 |
| [`loop`](loop.md) | ループ 1 件 | 2 | 0 |  |
| [`loops`](loops.md) | ループ | 1 | 0 |  |
| [`missions`](missions.md) | dots に任せる任務 | 3 | 10 |  |
| [`monitor`](monitor.md) | 稼働の様子 | 4 | 0 | 1 |
| [`operation-board`](operation-board.md) | 審査と子の様子 | 2 | 0 |  |
| [`operation-reply`](operation-reply.md) | 返事の全文 | 1 | 0 |  |
| [`operation-run`](operation-run.md) | 実行 1 件 | 3 | 7 |  |
| [`operations`](operations.md) | 運営 | 4 | 1 |  |
| [`org-budget`](org-budget.md) | AI の予算 | 0 | 6 |  |
| [`org-budget-companies`](org-budget-companies.md) | 会社ごとの AI の予算 | 0 | 2 | 2 |
| [`org-budget-keys`](org-budget-keys.md) | ID を隠す鍵 | 0 | 2 | 2 |
| [`org-budget-people`](org-budget-people.md) | 人ごとの AI の予算 | 0 | 6 | 6 |
| [`org-budget-records`](org-budget-records.md) | AI の使った記録 | 0 | 3 |  |
| [`overview`](overview.md) | オーバービュー | 4 | 0 | 1 |
| [`patrol`](patrol.md) | 巡回の素材と知識 | 2 | 1 | 3 |
| [`patrol-defaults`](patrol-defaults.md) | 子会社の、巡回の初めの決まり | 2 | 1 | 2 |
| [`patrol-learning`](patrol-learning.md) | 巡回の学びの記録 | 1 | 0 | 1 |
| [`patrol-run`](patrol-run.md) | 巡回の走った記録 1 件 | 1 | 0 | 1 |
| [`patrol-runs`](patrol-runs.md) | 巡回の走った記録 | 1 | 0 | 1 |
| [`project`](project.md) | プロジェクト 1 件の設定 | 1 | 7 |  |
| [`project-notices`](project-notices.md) | プロジェクトの知らせ | 1 | 1 |  |
| [`project-tests`](project-tests.md) | 審査のテスト | 1 | 2 |  |
| [`project-work`](project-work.md) | プロジェクトの今 | 2 | 1 |  |
| [`projects`](projects.md) | プロジェクトの登録 | 1 | 1 |  |
| [`proposal`](proposal.md) | 提案 1 件 | 1 | 2 |  |
| [`proposals`](proposals.md) | 起動の提案 | 1 | 0 |  |
| [`prs`](prs.md) | PR の列 | 2 | 0 |  |
| [`report`](report.md) | 日報 1 件 | 1 | 0 | 1 |
| [`reports`](reports.md) | 日報 | 1 | 1 | 2 |
| [`requester-profiles`](requester-profiles.md) | 依頼者メモ | 2 | 2 |  |
| [`rule`](rule.md) | ルール 1 件 | 5 | 6 | 3 |
| [`rule-log`](rule-log.md) | ルールを直した記録 | 1 | 0 |  |
| [`rule-new`](rule-new.md) | ルールを足す | 3 | 2 | 2 |
| [`rules`](rules.md) | ルール | 3 | 2 |  |
| [`run`](run.md) | 走行 1 件 | 1 | 1 | 1 |
| [`services`](services.md) | つながり | 5 | 0 |  |
| [`session`](session.md) | セッション 1 件 | 2 | 10 | 12 |
| [`session-files`](session-files.md) | 会話に付いたファイル | 2 | 0 | 2 |
| [`session-record`](session-record.md) | セッションの作業の記録 | 3 | 3 | 6 |
| [`session-run`](session-run.md) | 頼んだ仕事の答え | 1 | 0 |  |
| [`session-runs`](session-runs.md) | 頼んだ仕事 | 1 | 0 |  |
| [`session-work`](session-work.md) | セッションのタスクと審査 | 8 | 1 | 6 |
| [`sessions`](sessions.md) | セッション | 1 | 0 |  |
| [`settings`](settings.md) | 設定 | 1 | 1 |  |
| [`settings-auto-loop`](settings-auto-loop.md) | オートループ | 1 | 1 |  |
| [`settings-clients`](settings-clients.md) | クライアントの鍵 | 0 | 4 |  |
| [`settings-cost`](settings-cost.md) | コストの上限 | 2 | 1 | 1 |
| [`settings-discord`](settings-discord.md) | Discord の設定 | 2 | 5 |  |
| [`settings-discord-relay`](settings-discord-relay.md) | Discord の中継 | 1 | 1 |  |
| [`settings-issues`](settings-issues.md) | GitHub の Issue | 2 | 3 |  |
| [`settings-jobs`](settings-jobs.md) | 定期実行 | 2 | 3 | 1 |
| [`settings-lictor`](settings-lictor.md) | Lictor の始め方 | 2 | 1 |  |
| [`settings-line`](settings-line.md) | LINE の中継 | 3 | 8 |  |
| [`settings-models`](settings-models.md) | モデルの設定 | 1 | 3 | 4 |
| [`settings-nexus`](settings-nexus.md) | Nexus の設定 | 1 | 3 |  |
| [`settings-reaction-emoji`](settings-reaction-emoji.md) | 絵文字と動き | 2 | 2 |  |
| [`settings-reaction-skills`](settings-reaction-skills.md) | 絵文字とスキル | 2 | 5 |  |
| [`settings-reactions`](settings-reactions.md) | リアクションの作業 | 2 | 2 |  |
| [`settings-revisor`](settings-revisor.md) | Revisor の設定 | 1 | 1 |  |
| [`settings-runtime`](settings-runtime.md) | 運転のスイッチ | 3 | 4 |  |
| [`settings-slack`](settings-slack.md) | Slack の設定 | 2 | 4 |  |
| [`settings-web-hosts`](settings-web-hosts.md) | 画面を開くホスト | 1 | 1 | 2 |
| [`settings-workspace`](settings-workspace.md) | 作業の場所 | 2 | 1 |  |
| [`setup`](setup.md) | 初めの設定 | 2 | 0 |  |
| [`skill-record`](skill-record.md) | スキルの記録 1 件 | 1 | 0 |  |
| [`skill-records`](skill-records.md) | スキルの見張り | 1 | 0 |  |
| [`staff`](staff.md) | 社員名簿 | 1 | 3 |  |
| [`subsidiaries`](subsidiaries.md) | 子会社と窓口 | 2 | 1 |  |
| [`subsidiary`](subsidiary.md) | 子会社 1 件 | 2 | 5 | 3 |
| [`subsidiary-notices`](subsidiary-notices.md) | 子会社の知らせと、見せるサービス | 4 | 2 |  |
| [`subsidiary-people`](subsidiary-people.md) | 子会社の依頼と止めた人 | 1 | 1 |  |
| [`subsidiary-tasks`](subsidiary-tasks.md) | 子会社の委託 | 3 | 5 | 6 |
| [`subsidiary-teams`](subsidiary-teams.md) | 子会社のチーム | 1 | 2 |  |
| [`taskflow`](taskflow.md) | タスクの流れ | 1 | 0 |  |
| [`team`](team.md) | チーム 1 件 | 4 | 0 | 2 |
| [`team-settings`](team-settings.md) | チームの設定とルール | 3 | 4 |  |
| [`teams`](teams.md) | チーム | 2 | 1 | 1 |
| [`use-case`](use-case.md) | 使い方 1 件 | 3 | 7 |  |
| [`use-cases`](use-cases.md) | 使い方 | 2 | 1 |  |
| [`voice-buddy`](voice-buddy.md) | イオ | 1 | 1 | 2 |
| [`work`](work.md) | プロジェクトごとの作業 | 1 | 0 |  |
| [`work-items`](work-items.md) | 作業の一覧 | 1 | 0 |  |
| [`work-log`](work-log.md) | 作業ログ 1 件 | 1 | 0 | 1 |
| [`work-logs`](work-logs.md) | 作業ログ | 1 | 0 | 1 |
| [`worker-tokens`](worker-tokens.md) | ワーカー | 3 | 6 |  |
| [`workflow`](workflow.md) | ワークフロー 1 件 | 2 | 3 |  |
| [`workflows`](workflows.md) | ワークフロー | 2 | 0 |  |
| [`workplace`](workplace.md) | 職場 | 4 | 1 | 3 |
| [`workspace-tidy`](workspace-tidy.md) | 作業フォルダの整理 | 1 | 1 | 2 |
