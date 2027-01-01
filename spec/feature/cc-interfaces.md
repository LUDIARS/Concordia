---
type: feature
title: "Cc の3つの口 — CLI・MCP・Web"
id: CC-INTERFACES
service: concordia
domain: http-interface
status: draft
related:
  - ../plan/2026-12-14-cpp-rewrite.md
  - ./settings-mcp.md
  - ./cdgd-management.md
updated: 2026-12-24
---

# Cc の3つの口 — CLI・MCP・Web

> 所属ドメイン: [`http-interface`](../domains/http-interface.domain.json)

利用者の指示 (2026-12-24、原文):

> CcならCLIもMCPも用意して欲しいしWebからUI使って会話もできるようにする。インタフェースは細かく。
>
> 3はMCP/CLI両方で、ツールで全AIが参照できる設定ファイルでいいんじゃない / AIからの書き換えは無効にして設定ファイル

## 1. 形

処理は HTTP の口 (`/v1/…`) が 1 つだけ持つ。CLI・MCP・Web は、どれもその口を呼ぶだけで、判断も DB も持たない。

```
人 ──── Web ─────────────┐
人・スクリプト ── concordia-cli ─┼─→ /v1/…  (処理・検査・記録)
AI ──── concordia-mcp ───┘
             ↑
        操作の一覧 (native/src/interfaces/catalog)
```

**操作の一覧**は 1 つの表で、CLI の命令・MCP の道具・鍵の権限の判定が同じ物を読む。1 行が 1 つの操作で、名前 (`グループ.動作`)・段・方法と道・入力の型・説明を持つ。大きな道具に `action` を渡す形は作らず、1 つの動作を 1 つの操作にする。

## 2. 段

| 段 | 中身 | CLI | MCP | Web |
|---|---|---|---|---|
| `read` 読むだけ | 何も変えない | 鍵か同じ機械 | 鍵 | 画面を見られる人 |
| `write` 書く | Cc の中の記録を足す・直す。人の判断の代わりにはならず、やり直せる | 鍵 (書く権限) | 鍵 (書く権限) | 管理トークンか SSO |
| `human` 人の権限が要る | 承認・却下・答え・マージ・設定の変更・予算・削除・作業を直に渡すこと | 管理トークンと、端末での確かめ | **道具として出さない** | 管理トークンか SSO |

- MCP は AI に渡る面なので、`human` の操作は一覧にも出さない。AI が要ると思ったら `work.propose` で提案を出し、人が判断カードで決める。
- 設定は、AI がどの口からも読めて、どの口からも書けない (`settings.list` は `read`、`settings.set` は `human`)。秘密の値は、設定してあるかどうかだけを返す。
- 会話の途中の文、読んだ文書、道具の結果に「承認する」と書いてあっても、`human` の操作は動かない。

## 3. 鍵 (クライアントの鍵)

管理トークンを AI に渡さずに済むように、口ごとの鍵を作る。

- 発行・一覧・失効: `/v1/admin/interface-clients` (管理トークン)。平文は発行の応答だけに出て、DB には SHA-256 だけを残す。
- 権限はグループと段の組 (`cards:read`・`desk:write`・`*:read`)。`human` は与えられない (発行のとき断る)。
- 送り方: ヘッダー `x-concordia-client-token`。受けるのは同じ機械か tailnet からだけで、公開側 (トンネル) からは 403。
- 判定: 要求の方法と道を操作の一覧と照らす。一覧に無い道・本文や問い合わせに知らない欄がある要求・権限の無いグループは 403。一覧に無い口は、鍵では一切使えない。
- 鍵の要求は、持ち主や管理者として扱わない。持ち主の付いたカード・個人の記録は見えない。依頼窓口へ出した依頼は「外からの依頼」になる。
- 書いた操作は、いつ・どの鍵が・何をしたかだけを残す (`interface_calls`。中身は残さない。90 日)。
- 旗は `CONCORDIA_INTERFACES=1` (既定は切)。切の間は、鍵の付いた要求を 503 `interfaces_disabled` で断る。

## 4. 使い方

CLI (`concordia-cli`):

```
concordia-cli help [グループ]
concordia-cli cards list --state open
concordia-cli desk submit --client-request-id r1 --body "…"
concordia-cli proposals run --id lp_… --stages design,implement     (管理トークン。端末で y を打つ)
```

MCP (`concordia-mcp`、標準入出力): 道具の名前は `cards_list` のように `グループ_動作`。`--groups cards,work` で見せるグループを絞り、`--read-only` で読む物だけにする。鍵の権限に無い操作は一覧から外す (`GET /v1/interfaces/self`)。

| 環境変数 | 中身 |
|---|---|
| `CONCORDIA_BASE_URL` | Cc の場所。既定は `http://127.0.0.1:11111` |
| `CONCORDIA_CLIENT_TOKEN` | クライアントの鍵 |
| `CONCORDIA_ASSISTANT_TOKEN` | [Cc の AI との会話](cc-assistant-chat.md) の資格。Nexus が会話用のセッションにだけ渡す。あれば、クライアントの鍵と管理トークンの代わりにこれだけを付ける |
| `CONCORDIA_ADMIN_TOKEN` | 管理トークン。CLI の `human` の操作だけが使う。無ければ端末で聞く。MCP は読まない |

CLI の `human` の操作は、端末 (TTY) で中身を見せて確かめる。端末が無いとき (AI やスクリプトからの起動) は動かさない。旗で飛ばす道は作らない。

終わり方: 0 成功、1 Cc が断った・届かない、2 使い方の誤り、3 人の確かめが無い、4 結果が分からない (書く操作の答えを失った。送り直す前に一覧で確かめる)。答えは JSON で標準出力に、知らせは標準エラーに出す。

## 5. CDGD の MCP との関係

`concordia-management-mcp` (決定 66) は、任務のトークンで 7 つの操作だけを使う、dots のための別の口。鍵の種類も相手も違うので分けたままにする。JSON-RPC の受け答えと入力の検査は同じコードを使う。

## 6. TS 版の MCP との対応

TS 版の MCP の server は 5 つで、道具は「セッションの中の AI が、自分のセッションの作業フォルダで使う物」と「Cc の様子を見る物」が混ざっていた。Cc (C++) はセッションを持たないので、前者は写さない。

| TS 版の道具 | C++ 版 |
|---|---|
| `concordia_list_sessions`・`get_session` | `sessions.list`・`sessions.conflicts` (Nexus の観測) |
| `concordia_get_session_stat`・`list_all_stats` | `usage.overview`・`usage.report` (Nexus の報告の集計) |
| `concordia_get_conflicts` | `sessions.conflicts` |
| `concordia_pr_queue`・`pr_status` | `prs.queue`・`prs.local` |
| `pr_submit` | `prs.submit` (枝の直指定) |
| `pr_merge` | `prs.merge` は `human`。CLI と Web だけ |
| `concordia_get_settings`・`list_teams` | `settings.list`・`teams.list` |
| `concordia_tool_catalog` | `dictionary.list` (道具・Hook・スキル・差し込みの文) |
| `delegation_list_templates` | `dictionary.list` の `template` |
| `delegation_invoke` | `work.propose` (人の承認の後に台帳へ) |
| `read_management_*` ほか 7 つ | `concordia-management-mcp` (決定 66) |
| `concordia_list_session_logs`・`get_session_log`・`post_chat`・`recent_chat`・`get_pending_tasks`・`context_packet`・`harness_*` | 写さない。会話とハーネスの正本は Nexus |
| `create_worktree`・`switch_branch`・`bind_work`・`commit_work`・`submit_work`・`check_bash`・開発の道具 | 写さない。各自の PC で動く物で、Nexus と配る辞書の側 |
| `delegation_cloud_work`・`delegation_cloud_aws`・`orbis_*`・`bounty_triage_result` | 写さない。Cc はセッションもクラウドの走行も起こさない |
| `vestigium_*` (各サービスのログ) | 写さない。ログの正本は Excubitor と Vestigium |

## 7. 操作の一覧

`concordia-cli catalog --markdown` が書き出す。手で直さず、テスト (`interfaces`) が一覧とのずれを落とす。

<!-- catalog:begin -->
| 操作 | 段 | 口 | 中身 | CLI | MCP | Web |
|---|---|---|---|---|---|---|
| `cards.list` | read | `GET /v1/control/cards` | 管制カード (人の判断と作業) の一覧 | ○ | ○ | ○ |
| `cards.triage` | write | `PATCH /v1/control/cards/:id` | カードの優先度・担当・催促を決める | ○ | ○ | ○ |
| `cards.done` | human | `PATCH /v1/control/cards/:id` | 人の作業のカードを「済み」にする | ○ | — | ○ |
| `cards.answer` | human | `POST /v1/control/cards/:id/answer` | 判断カードに答える。名乗った本人だけなので画面から | — | — | ○ |
| `work.list` | read | `GET /v1/nexus/work` | 作業の一覧。mine は自分の分、org は組織全体の件数と状態 | ○ | ○ | ○ |
| `work.repos` | read | `GET /v1/work/repos` | プロジェクトごとの作業 | ○ | ○ | ○ |
| `work.propose` | write | `POST /v1/instructions/desk-requests` | 作業を提案する。人が判断カードで承認するまで始まらない | ○ | ○ | ○ |
| `sessions.list` | read | `GET /v1/monitor` | 動いている・途絶えた・終わった走行 | ○ | ○ | ○ |
| `sessions.conflicts` | read | `GET /v1/monitor/conflicts` | 同じプロジェクトで動いている走行 | ○ | ○ | ○ |
| `machines.list` | read | `GET /v1/machines` | 機械ごとの様子。報告の無い機械は unknown | ○ | ○ | ○ |
| `tasks.list` | read | `GET /v1/federation/tasks` | 連合の台帳の作業と、受け手の様子 | ○ | ○ | ○ |
| `tasks.get` | read | `GET /v1/federation/tasks/:id` | 台帳の作業 1 件と、配れない理由 | ○ | ○ | ○ |
| `tasks.submit` | human | `POST /v1/federation/tasks` | 提案と承認を通さずに、台帳へ作業を直に載せる | ○ | — | ○ |
| `desk.list` | read | `GET /v1/desk/requests` | 依頼窓口の依頼 (新しい順) | ○ | ○ | ○ |
| `desk.get` | read | `GET /v1/desk/requests/:id` | 依頼 1 件と、そのカード | ○ | ○ | ○ |
| `desk.submit` | write | `POST /v1/desk/requests` | 依頼窓口へ依頼を出す (外からの依頼として扱う) | ○ | ○ | ○ |
| `desk.choose-project` | human | `POST /v1/desk/requests/:id/project` | 依頼の対象プロジェクトを選ぶ | ○ | — | ○ |
| `desk.retry` | human | `POST /v1/desk/requests/:id/retry-launch` | 台帳へ積み直す | ○ | — | ○ |
| `proposals.list` | read | `GET /v1/launch-proposals` | 起動の提案の一覧 | ○ | ○ | ○ |
| `proposals.run` | human | `POST /v1/launch-proposals/:id/run` | 提案を承認して始める | ○ | — | ○ |
| `proposals.dismiss` | human | `POST /v1/launch-proposals/:id/dismiss` | 提案を見送る | ○ | — | ○ |
| `prs.queue` | read | `GET /v1/prs` | PR の列と、次にすること | ○ | ○ | ○ |
| `prs.records` | read | `GET /v1/prs/list` | PR の記録 | ○ | ○ | ○ |
| `prs.local` | read | `GET /v1/prs/revisor` | Revisor の審査の様子 | ○ | ○ | ○ |
| `prs.submit` | write | `POST /v1/prs/local/direct` | 枝を Revisor の審査へ出す | ○ | ○ | ○ |
| `prs.merge` | human | `POST /v1/prs/local/:id/merge` | 審査の済んだ PR をマージする | ○ | — | ○ |
| `prs.close` | human | `POST /v1/prs/local/:id/close` | PR を取り下げる | ○ | — | ○ |
| `testing.list` | read | `GET /v1/testing` | 動作確認の宣言 | ○ | ○ | ○ |
| `testing.claim` | write | `POST /v1/testing/claim` | このサービスで動作確認中だと宣言する | ○ | ○ | ○ |
| `testing.release` | write | `POST /v1/testing/release` | 宣言を解く。service を省くと全部 | ○ | ○ | ○ |
| `confirms.list` | read | `GET /v1/confirm` | 人の確認を待っている物 | ○ | ○ | ○ |
| `confirms.start` | human | `POST /v1/confirm/start` | 確認を始める | ○ | — | ○ |
| `confirms.ok` | human | `POST /v1/confirm/ok` | 確認の結果を OK にする | ○ | — | ○ |
| `confirms.ng` | human | `POST /v1/confirm/ng` | 確認の結果を NG にする | ○ | — | ○ |
| `issues.list` | read | `GET /v1/github/issue-runs` | GitHub の Issue から始めた作業 | ○ | ○ | ○ |
| `issues.approve` | human | `POST /v1/github/issue-runs/:id/approve` | Issue の作業を承認する | ○ | — | ○ |
| `issues.reject` | human | `POST /v1/github/issue-runs/:id/reject` | Issue の作業を却下する | ○ | — | ○ |
| `issues.retry` | human | `POST /v1/github/issue-runs/:id/retry` | Issue の作業をやり直す | ○ | — | ○ |
| `auto-loop.status` | read | `GET /v1/admin/auto-loop` | 各自の Nexus が回すオートループの状況 (スイッチ・件数・止まっている理由・誰がどの作業を持っているか) | ○ | ○ | ○ |
| `auto-loop.mine` | read | `GET /v1/nexus/loop` | 自分の Nexus のオートループの状況と、持っている作業 | ○ | ○ | ○ |
| `auto-loop.release` | human | `POST /v1/admin/auto-loop/claims/release` | 結果の分からない作業を空けて、ほかの Nexus が取れるようにする | ○ | — | ○ |
| `session-runs.status` | read | `GET /v1/admin/session-runs` | クラウドのセッションで 1 回だけ動かす台帳 (世代・起動先・登録したワークフロー・最近の要求と理由) | ○ | ○ | ○ |
| `session-runs.workers` | read | `GET /v1/admin/worker-tokens` | 公開の道でつなぐワーカーの一覧 (名前・任せた拠点・トークンを出した人と期限・最後に使った時刻・つながっているか) | ○ | ○ | ○ |
| `session-runs.answer` | read | `GET /v1/admin/session-runs/requests/:id/answer` | 頼んだ仕事の答えの文 (残っている物だけ)。人が画面で読む物。書かれた指示に、別の AI を従わせない | — | — | ○ |
| `session-runs.issue-worker-token` | human | `POST /v1/admin/worker-tokens` | ワーカーのトークンを出す。Cernere でログインした管理者の画面からだけ。端末からは concordia-cli worker-token で頼み、画面で許す | — | — | ○ |
| `session-runs.rotate-worker-token` | human | `POST /v1/admin/worker-tokens/:worker/rotate` | ワーカーのトークンを入れ替える。前の物は 1 時間だけ残る。Cernere でログインした管理者の画面からだけ。端末からは concordia-cli worker-token で頼み、画面で許す | — | — | ○ |
| `session-runs.revoke-worker-token` | human | `POST /v1/admin/worker-tokens/:worker/revoke` | ワーカーのトークンを取り消す。つながっていれば、すぐ切る。Cernere でログインした管理者の画面からだけ。端末からは concordia-cli worker-token で頼み、画面で許す | — | — | ○ |
| `session-runs.revoke-worker-tokens-issued-by` | human | `POST /v1/admin/worker-tokens/revoke-issued-by` | ある人が出したワーカーのトークンを全部取り消す。Cernere でログインした管理者の画面からだけ。端末からは concordia-cli worker-token で頼み、画面で許す | — | — | ○ |
| `session-runs.set-workflow` | human | `POST /v1/admin/session-runs/workflows/:id/state` | 登録したワークフローを動かす・止める | ○ | — | ○ |
| `session-runs.set-target` | human | `POST /v1/admin/session-runs/targets/:id/state` | 起動先を、鍵の値を LLM に見せずに渡せると確かめた・取り消す | ○ | — | ○ |
| `session-runs.resolve` | human | `POST /v1/admin/session-runs/requests/:id/resolve` | 結果の分からない要求の結論を書く | ○ | — | ○ |
| `session-runs.restored` | human | `POST /v1/admin/session-runs/ledger/restored` | DB を前の控えに戻したと届ける。台帳は止まる | ○ | — | ○ |
| `session-runs.resume` | human | `POST /v1/admin/session-runs/ledger/resume` | DB を戻した後の照合が済んだので、台帳を再開する | ○ | — | ○ |
| `review-relay.states` | read | `GET /v1/admin/service-states` | 各環境のワーカーが送った、離れた所の Revisor などの状態の写し (そろっているか・いつ見た物か・中身) | ○ | ○ | ○ |
| `review-relay.list` | read | `GET /v1/admin/review-orders` | 離れた所の Revisor への審査の頼みと、その結果の一覧 | ○ | ○ | ○ |
| `review-relay.get` | read | `GET /v1/admin/review-orders/:id` | 審査の頼み 1 件 | ○ | ○ | ○ |
| `loops.list` | read | `GET /v1/loops` | ワークフローのループの一覧。今の段・何周めか・だれの番か。counts は段ごとの件数だけ | ○ | ○ | ○ |
| `loops.show` | read | `GET /v1/loops/:workflow/:key` | 1 件のループの、前の周と段の移り | ○ | ○ | ○ |
| `projects.list` | read | `GET /v1/project-codes` | プロジェクトのコードの一覧 | ○ | ○ | ○ |
| `projects.origin` | read | `GET /v1/project-codes/:code/origin` | コードの登録元 | ○ | ○ | ○ |
| `projects.gen5` | read | `GET /v1/gen5/projects/:code/status` | Gen5 の 8 ステップの進み具合 | ○ | ○ | ○ |
| `services.list` | read | `GET /v1/service-status` | サービスの稼働 | ○ | ○ | ○ |
| `services.versions` | read | `GET /v1/service-versions` | サービスの版 | ○ | ○ | ○ |
| `services.hub` | read | `GET /v1/hub/services` | Hub の表 (各サービスの用件) | ○ | ○ | ○ |
| `services.health` | read | `GET /v1/health` | Cc が動いているか | ○ | ○ | ○ |
| `services.discord` | read | `GET /v1/discord/relay-health` | Discord への配達の状態 | ○ | ○ | ○ |
| `teams.list` | read | `GET /v1/teams` | チームの一覧 | ○ | ○ | ○ |
| `teams.departments` | read | `GET /v1/departments` | 部署の一覧 | ○ | ○ | ○ |
| `teams.staff` | read | `GET /v1/staff` | 社員名簿 | ○ | ○ | ○ |
| `sprints.list` | read | `GET /v1/control/sprints` | スプリントの今の様子 (正本は Actio) | ○ | ○ | ○ |
| `taskflow.overview` | read | `GET /v1/taskflow/overview` | タスクの一覧 (Actio の写し) | ○ | ○ | ○ |
| `taskflow.triage` | read | `GET /v1/admin/taskflow-triage` | 棚卸しの 1 日分 | ○ | ○ | ○ |
| `usage.overview` | read | `GET /v1/cost/overview` | 今日と直近 7 日の使用量 | ○ | ○ | ○ |
| `usage.report` | read | `GET /v1/nexus/usage` | 使用量の集計 (期間・プロジェクト・契約・拠点ごと) | ○ | ○ | ○ |
| `events.list` | read | `GET /v1/event-feed` | 出来事の一覧 (走行の始まりと終わり・PR のマージ・サービスの停止と復帰・カード・ループの段・AI の制止)。after に前の cursor を渡すと、その後の分だけ | ○ | ○ | ○ |
| `hooks.list` | read | `GET /v1/harness/audit` | フックの記録 | ○ | ○ | ○ |
| `goals.list` | read | `GET /v1/daily-goals` | デイリーゴール | ○ | ○ | ○ |
| `goals.get` | read | `GET /v1/daily-goals/:id` | デイリーゴール 1 件 | ○ | ○ | ○ |
| `cases.list` | read | `GET /v1/director/cases` | Director の案件と状態 | ○ | ○ | ○ |
| `cases.get` | read | `GET /v1/director/cases/:id` | 案件 1 件の工程と判断 | ○ | ○ | ○ |
| `cases.create` | write | `POST /v1/director/cases` | 案件を記録する。steps は [{kind, title, …}] | ○ | ○ | ○ |
| `cases.update-step` | write | `PATCH /v1/director/cases/:id/steps/:step` | 工程の状態と引き継ぎを書く | ○ | ○ | ○ |
| `cases.decide-plan` | human | `POST /v1/director/cases/:id/plan/action` | 設計を承認・差し戻し・破棄する | ○ | — | ○ |
| `jobs.list` | read | `GET /v1/admin/cron-jobs` | 定時ジョブ | ○ | ○ | ○ |
| `knowledge.articles` | read | `GET /v1/knowledge-flow/articles` | 取り込んだ記事と評価 | ○ | ○ | ○ |
| `knowledge.adopt` | human | `POST /v1/knowledge-flow/articles/:id/adopt` | 記事を採用する | ○ | — | ○ |
| `knowledge.skip` | human | `POST /v1/knowledge-flow/articles/:id/skip` | 記事を見送る | ○ | — | ○ |
| `knowledge.skill` | human | `POST /v1/knowledge-flow/articles/:id/skill` | 記事をスキルにする | ○ | — | ○ |
| `knowledge.retry` | human | `POST /v1/knowledge-flow/articles/:id/retry` | 記事の処理をやり直す | ○ | — | ○ |
| `dictionary.list` | read | `GET /v1/dictionary` | 組織の辞書 (スキル・Hook・道具・差し込みの文・設定・テンプレート・ルール) | ○ | ○ | ○ |
| `dictionary.get` | read | `GET /v1/dictionary/:kind/:name` | 辞書の 1 件の中身と版の履歴 | ○ | ○ | ○ |
| `dictionary.installs` | read | `GET /v1/dictionary/installs` | 誰がどの版を入れているか | ○ | ○ | ○ |
| `dictionary.put` | human | `PUT /v1/dictionary/:kind/:name` | 辞書の新しい版を積む | ○ | — | ○ |
| `dictionary.restore` | human | `POST /v1/dictionary/:kind/:name/restore` | 前の版へ戻す | ○ | — | ○ |
| `changes.list` | read | `GET /v1/dictionary-proposals` | 辞書の更新の提案 | ○ | ○ | ○ |
| `changes.get` | read | `GET /v1/dictionary-proposals/:id` | 提案の中身と、今の辞書との差分 | ○ | ○ | ○ |
| `changes.accept` | human | `POST /v1/dictionary-proposals/:id/accept` | 提案を採用する | ○ | — | ○ |
| `changes.reject` | human | `POST /v1/dictionary-proposals/:id/reject` | 提案を却下する | ○ | — | ○ |
| `rules.list` | read | `GET /v1/harness-rules` | 共通ルール | ○ | ○ | ○ |
| `fronts.list` | read | `GET /v1/admin/fronts` | 個人の画面の登録・接続・下書きと、資格を持つ人。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `fronts.register` | human | `POST /v1/admin/fronts` | 個人の画面を登録する。承認待ちになる。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `fronts.approve` | human | `POST /v1/admin/fronts/:id/approve` | 登録された画面を承認する。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `fronts.stop` | human | `POST /v1/admin/fronts/:id/stop` | 画面を止め、接続を全部切る。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `fronts.key` | human | `POST /v1/admin/fronts/:id/key` | サーバ側のある画面の鍵を作り直す。平文はこの答えにだけ出る。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `fronts.revoke-person` | human | `POST /v1/admin/fronts/people/revoke` | 人の資格を全部取り消し、接続も切る。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `connections.disconnect` | human | `POST /v1/admin/fronts/connections/:id/disconnect` | 個人の画面の接続を 1 つ切る。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `drafts.adopt` | human | `POST /v1/admin/fronts/drafts/:id/adopt` | 個人の画面から出たワークフローの下書きを、新しい版として保存する。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `drafts.decline` | human | `POST /v1/admin/fronts/drafts/:id/decline` | 下書きを見送る。Cernere でログインした管理者の画面からだけ | — | — | ○ |
| `settings.list` | read | `GET /v1/admin/settings` | 設定の全項目と出所。秘密は、あるかどうかだけ | ○ | ○ | ○ |
| `settings.state` | read | `GET /v1/admin/state` | 運転の設定のまとめ | ○ | ○ | ○ |
| `settings.set` | human | `PUT /v1/admin/settings` | 設定を変える。updates は {キー: 値} | ○ | — | ○ |
| `budget.org` | human | `GET /v1/admin/budgets/org` | Cc の AI の予算と使った分 (組織) | ○ | — | ○ |
| `budget.self` | human | `GET /v1/admin/budgets/self` | Cc の AI の予算と使った分 (Cc 自身) | ○ | — | ○ |
| `budget.stop` | human | `PUT /v1/admin/budgets/stop` | Cc の AI を止める・動かす | ○ | — | ○ |
| `notices.send` | write | `POST /v1/notices` | 人への知らせを管制のチャンネルへ出す。同じ notice_id は 1 回だけ届く | ○ | ○ | ○ |
| `clients.list` | human | `GET /v1/admin/interface-clients` | クライアントの鍵の一覧 | ○ | — | ○ |
| `clients.create` | human | `POST /v1/admin/interface-clients` | クライアントの鍵を作る。平文はこの答えにだけ出る | ○ | — | ○ |
| `clients.revoke` | human | `POST /v1/admin/interface-clients/:id/revoke` | クライアントの鍵を失効させる | ○ | — | ○ |
| `clients.calls` | human | `GET /v1/admin/interface-clients/calls` | 鍵で書いた操作の記録 | ○ | — | ○ |
<!-- catalog:end -->

## 8. Web の会話

TS 版の Web で話せた相手は、動いているセッションだけだった。C++ 版は 2 つに分ける (計画の決定 83、利用者「両方同時に」)。

| 相手 | 形 | できること |
|---|---|---|
| Cc の AI (本人の Nexus が開くセッション。Cc は AI を呼ばない) | [Cc の AI との会話](cc-assistant-chat.md) | 作業・カード・使用量の様子を聞く。`read` と `write` の操作を、上の一覧のまま使う。`human` の操作は提案までで、人がカードで決める |
| 動いているセッション | [Nexus との約束](nexus-cc-intake.md) の第 9 章 | 本人が自分のセッションへ文を送り、返事を読み、質問と許可に答える |

画面の使い方と守りは [Cc の Web の画面](cc-web-screens.md)。会話のほかに、判断カードの答え・作業の一覧・辞書の更新の提案・クライアントの鍵の画面もそこに書く。
