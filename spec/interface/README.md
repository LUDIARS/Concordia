---
type: interface
title: "Concordia の API 一覧"
service: concordia
domain: http-interface
status: implemented
related:
  - ../feature/cc-interfaces.md
  - ./service-schema.md
updated: 2026-12-25
---

# Concordia の API 一覧

C++ 版 (`native/`) が外から受ける口の全部を載せる。書式は AIFormat の
[FORMAT_API.md](https://github.com/LUDIARS/AIFormat/blob/main/FORMAT_API.md) に従う。

- 確かめた版: `cpp/kiyaku-9-nexus` ([ba71eb6](https://github.com/LUDIARS/Concordia/commit/ba71eb68)、2026-12-25)。コードを読んだ結果で、動かしていない。「認証と認可」は、C++ 版が本番へ出る時の決まりを書く。
- TS 版 (`src/`) だけにある口は [service-schema.md](service-schema.md) にある。C++ 版が写していない口は [下の節](#写していない口) に理由を書く。
- API の定義でない文書: [model-catalog-port.md](model-catalog-port.md)、[runtime-boundaries.md](runtime-boundaries.md)。

## 共通の決まり

どの API の節も、違う所だけを書く。書いていない事は、この節のとおりである。

### 口の土台

| 項目 | 値 |
|---|---|
| 経路 | HTTP/1.1。本文は JSON (UTF-8)。待ち受けは loopback だけで、既定は `127.0.0.1:11111`。loopback でない `CONCORDIA_HOST` では起動しない |
| 要求の大きさ | ヘッダー 8 KiB (超えたら 431)、本文 1 MiB (超えたら 413)。口ごとの上限は各節に書く |
| 接続 | 同時に 64 本。1 本で 100 要求まで。要求を 10 秒で読み切れなければ切る |
| 答えの期限 | 30 秒。過ぎたら 503 で答える。**仕事は止まらず、最後まで進む** |
| 作業の列 | 外を読む口と公開側の要求は、2 本の糸と 16 件の待ちの列で答える。溢れたら 503 `busy` (`Retry-After: 1`) |
| 無い道・違う method | 404 `not_found` / 405 `method_not_allowed` |
| 版 | 契約の版は 1。応答の欄の追加は互換、意味の変更と削除は互換でない |

### 誰が呼べるか

| 呼び名 | 通る相手 | 断るとき |
|---|---|---|
| **入口** | 公開ホストは Cernere の SSO を通った組織の owner / admin。それ以外 (この機械の loopback) はそのまま | 公開側だけ 401 / 403 / 503 (本文は文) |
| **閲覧** | 入口に加えて、管理者か、公開側でない loopback | 403 `loopback_only` |
| **管理** | 入口に加えて、管理トークン (`x-concordia-admin-token`) の一致 | 401 `admin_token_required`、403 `admin_token_mismatch` / `admin_token_not_configured` |
| **鍵** | loopback か tailnet から、クライアントの鍵 (`x-concordia-client-token`)。[操作の一覧](../feature/cc-interfaces.md)の `read` と `write` だけ | 401 `invalid_client_token`、403 `operation_not_listed` / `human_only` / `grant_missing` / `not_public` / `remote_not_allowed`、503 `interfaces_disabled` |

鍵は、上の 3 つのどれの口でも、一覧にある操作なら使える。その口だけの確かめ方があれば、節に書く。

### 要求と error の形

- error は `{"error": <code>, …}`。人が読む説明は `reason` か `detail` に入る。
- 本文が合わなければ 400 `invalid_body`。`detail` は `{formErrors, fieldErrors}`。
- 503 `busy` だけが、同じ要求をそのまま送り直してよい。ほかの 5xx と切断は、副作用のある口では結果が不明なので、読む口で確かめてから決める。
- 部品 (DB、設定、旗) が無いために使えない口は 503 か 404 で答える。どちらかは節に書く。

## 一覧

各行の名前から、定義の節へ飛べる。`使う相手` の「見つからない」は、LUDIARS の公開リポジトリに呼ぶコードが無いという意味である。
`cli` と `mcp` から呼べる操作は、[操作の一覧](../feature/cc-interfaces.md)が正本である。

### サービス操作と配備の API (22)

定義: [services.md](services.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`confirms.start`](services.md#confirmsstart) | `POST /v1/confirm/start` | チェーン (運び方は未確定) | 1000 / 9000000 | あり | `cli`、Discord の `/confirm` |
| [`confirms.ok`](services.md#confirmsok) | `POST /v1/confirm/ok` | チェーン (運び方は未確定) | 1000 / 5400000 | あり | `cli`、Discord の `/confirm` |
| [`confirms.ng`](services.md#confirmsng) | `POST /v1/confirm/ng` | チェーン (運び方は未確定) | 1000 / 3000000 | あり | `cli`、Discord の `/confirm` |
| [`confirms.list`](services.md#confirmslist) | `GET /v1/confirm` | 単発 | 1000 / - | なし | `cli`、`mcp`、Discord |
| [`testing.claim`](services.md#testingclaim-と-testingrelease) | `POST /v1/testing/claim` | 単発 | 1000 / - | あり | `cli`、`mcp` |
| [`testing.release`](services.md#testingclaim-と-testingrelease) | `POST /v1/testing/release` | 単発 | 1000 / - | あり | `cli`、`mcp` |
| [`testing.list`](services.md#testinglist) | `GET /v1/testing` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`checkouts.lock`](services.md#checkoutslock) | `GET /v1/checkouts/lock` | 単発 | 1000 / - | なし | `revisor` |
| [`revisor.notice`](services.md#revisornotice) | `POST /v1/revisor/notices` | チェーン (運び方は未確定) | 1000 / 5400000 | あり | `revisor` (送る側はまだ無い) |
| [`events.service-deployed`](services.md#eventsservice-deployed) | `POST /v1/events/service-deployed` | チェーン (運び方は未確定) | 1000 / 60000 | あり | `excubitor` |
| [`events.release-published`](services.md#eventsrelease-published) | `POST /v1/events/release-published` | チェーン (運び方は未確定) | 1000 / 60000 | あり | `revisor` |
| [`events.package-updates`](services.md#eventspackage-updates) | `POST /v1/events/package-updates` | チェーン (運び方は未確定) | 1000 / 480000 | あり | `excubitor` |
| [`services.list`](services.md#serviceslist) | `GET /v1/service-status` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`services.subsidiary-settings`](services.md#servicessubsidiary) | `GET /v1/service-status/subsidiaries/:id/settings` | 単発 | 1000 / - | なし | `browser` |
| [`services.subsidiary-settings-set`](services.md#servicessubsidiary) | `PUT /v1/service-status/subsidiaries/:id/settings` | 単発 | 1000 / - | あり | `browser` |
| [`services.subsidiary-candidates`](services.md#servicessubsidiary) | `GET /v1/service-status/subsidiaries/:id/candidates` | 単発 | 1000 / - | なし | `browser` |
| [`services.subsidiary-status`](services.md#servicessubsidiary) | `GET /v1/service-status/subsidiaries/:id/status` | 単発 | 1000 / - | なし | `browser` |
| [`services.versions`](services.md#servicesversions) | `GET /v1/service-versions` | 単発 | 1000 / - | なし | `cli`、`mcp` |
| [`services.hub`](services.md#serviceshub) | `GET /v1/hub/services` | 単発 | 1000 / - | なし | `cli`、`mcp` |
| [`services.hub-notify`](services.md#serviceshub-notify) | `POST /v1/hub/notify` | 単発 | 1000 / - | なし | Hub に載るサービス |
| [`services.health`](services.md#serviceshealth) | `GET /api/health`、`/health`、`/v1/health` | 単発 | 1000 / - | なし | `excubitor`、`cli`、`mcp` |
| [`projects.gen5`](services.md#projectsgen5) | `GET /v1/gen5/projects/:code/status` | 単発 | 1000 / - | なし | `cli`、`mcp` |

### PR と Issue の API (17)

定義: [pull-requests.md](pull-requests.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`prs.queue`](pull-requests.md#prsqueue) | `GET /v1/prs` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`prs.digest`](pull-requests.md#prsqueue) | `GET /v1/prs/digest` | 単発 | 1000 / - | なし | `cli` |
| [`prs.records`](pull-requests.md#prsrecords) | `GET /v1/prs/list` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`prs.local`](pull-requests.md#prslocal) | `GET /v1/prs/revisor` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`prs.local-digest`](pull-requests.md#prslocal-digest) | `GET /v1/prs/revisor/digest` | 単発 | 1000 / - | なし | `cli` |
| [`prs.submit`](pull-requests.md#prssubmit) | `POST /v1/prs/local/direct` | チェーン (運び方は未確定) | 1000 / 60000 | あり | `cli`、`mcp` |
| [`prs.submit-session`](pull-requests.md#いつも断る口) | `POST /v1/prs/local` | 単発 | 1000 / - | なし | なし |
| [`prs.fast-lane`](pull-requests.md#いつも断る口) | `POST /v1/prs/local/:id/fast-lane` | 単発 | 1000 / - | なし | なし |
| [`prs.merge`](pull-requests.md#prsmerge) | `POST /v1/prs/local/:id/merge` | チェーン (運び方は未確定) | 1000 / 240000 | あり | `browser`、`cli` |
| [`prs.close`](pull-requests.md#prsclose) | `POST /v1/prs/local/:id/close` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`prs.revisor-config`](pull-requests.md#prsrevisor-config) | `GET /v1/admin/revisor/config` | 単発 | 1000 / - | なし | `browser` |
| [`issues.webhook`](pull-requests.md#issueswebhook) | `POST /v1/github/webhook` | 単発 | 1000 / - | あり | GitHub |
| [`issues.list`](pull-requests.md#issueslist) | `GET /v1/github/issue-runs` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`issues.approve`](pull-requests.md#issuesapprove) | `POST /v1/github/issue-runs/:id/approve` | チェーン (運び方は未確定) | 1000 / 300000 | あり | `browser`、`cli` |
| [`issues.reject`](pull-requests.md#issuesreject) | `POST /v1/github/issue-runs/:id/reject` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`issues.retry`](pull-requests.md#issuesretry) | `POST /v1/github/issue-runs/:id/retry` | チェーン (運び方は未確定) | 1000 / 900000 | あり | `browser`、`cli` |
| [`prs.forum-purge`](pull-requests.md#prsforum-purge) | `POST /v1/discord/test-forum/purge-closed` | チェーン (運び方は未確定) | 1000 / 600000 | あり | `cli` |

### 依頼と管制カードの API (37)

定義: [requests.md](requests.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`desk.submit`](requests.md#desksubmit) | `POST /v1/desk/requests` | チェーン (運び方は未確定) | 1000 / 604800000 | あり | `browser`、`cli`、`mcp` |
| [`desk.retry`](requests.md#deskretry) | `POST /v1/desk/requests/:id/retry-launch` | チェーン (運び方は未確定) | 1000 / 604800000 | あり | `browser`、`cli` |
| [`desk.choose-project`](requests.md#deskchoose-project) | `POST /v1/desk/requests/:id/project` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`desk.claim`](requests.md#deskclaim) | `POST /v1/desk/requests/:id/claim` | 単発 | 1000 / - | なし | 見つからない |
| [`desk.list`](requests.md#desklist-と-deskget) | `GET /v1/desk/requests` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`desk.get`](requests.md#desklist-と-deskget) | `GET /v1/desk/requests/:id` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`work.propose`](requests.md#workpropose) | `POST /v1/instructions/desk-requests` | チェーン (運び方は未確定) | 1000 / 1209600000 | あり | `cli`、`mcp`、出し手 (dots、duet、muse、grok、gemini) |
| [`proposals.run`](requests.md#proposalsrun) | `POST /v1/launch-proposals/:id/run` | チェーン (運び方は未確定) | 1000 / 604800000 | あり | `browser`、`cli` |
| [`proposals.dismiss`](requests.md#proposalsdismiss) | `POST /v1/launch-proposals/:id/dismiss` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`proposals.list`](requests.md#proposalslist-と-proposalstargets) | `GET /v1/launch-proposals` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`proposals.targets`](requests.md#proposalslist-と-proposalstargets) | `GET /v1/launch-proposals/targets` | 単発 | 1000 / - | なし | `browser` |
| [`owner-tickets.list`](requests.md#owner-ticketslist) | `GET /v1/owner-tickets` | 単発 | 1000 / - | なし | 見つからない |
| [`owner-device-keys.list`](requests.md#owner-device-keys) | `GET /v1/owner-device-keys` | 単発 | 1000 / - | なし | `browser` |
| [`owner-device-keys.issue`](requests.md#owner-device-keys) | `POST /v1/owner-device-keys` | 単発 | 1000 / - | あり | `browser` |
| [`owner-device-keys.revoke`](requests.md#owner-device-keys) | `POST /v1/owner-device-keys/:id/revoke` | 単発 | 1000 / - | あり | `browser` |
| [`owner-entry.instruct`](requests.md#owner-entryinstruct-と-remote-owner-entryinstruct) | `POST /v1/owner-entry/instructions` | チェーン (運び方は未確定) | 1000 / 604800000 | あり | 本人のウィジェットの橋 |
| [`remote-owner-entry.instruct`](requests.md#owner-entryinstruct-と-remote-owner-entryinstruct) | `POST /v1/remote-owner-entry/instructions` | チェーン (運び方は未確定) | 1000 / 604800000 | あり | 本人のリモート MCP |
| [`owner-entry.create-task`](requests.md#owner-entrycreate-task) | `POST /v1/owner-entry/tasks` | チェーン (運び方は未確定) | 1000 / 600000 | あり | 本人のウィジェットの橋 |
| [`owner-entry.options`](requests.md#owner-entryoptions-と-owner-entrysession-input) | `GET /v1/owner-entry/options` | 単発 | 1000 / - | なし | 本人のウィジェットの橋 |
| [`owner-entry.session-input`](requests.md#owner-entryoptions-と-owner-entrysession-input) | `POST /v1/owner-entry/session-inputs` | 単発 | 1000 / - | なし | 本人のウィジェットの橋 |
| [`remote-owner-entry.progress`](requests.md#remote-owner-entryprogress-と-remote-owner-entryget) | `GET /v1/remote-owner-entry/progress` | 単発 | 1000 / - | なし | 本人のリモート MCP |
| [`remote-owner-entry.get`](requests.md#remote-owner-entryprogress-と-remote-owner-entryget) | `GET /v1/remote-owner-entry/proposals/:id` | 単発 | 1000 / - | なし | 本人のリモート MCP |
| [`cards.list`](requests.md#cardslist) | `GET /v1/control/cards` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`cards.triage`](requests.md#cardstriage-と-cardsdone) | `PATCH /v1/control/cards/:id` | 単発 | 1000 / - | あり | `browser`、`cli`、`mcp` |
| [`cards.done`](requests.md#cardstriage-と-cardsdone) | `PATCH /v1/control/cards/:id` (`done: true`) | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`cards.answer`](requests.md#cardsanswer) | `POST /v1/control/cards/:id/answer` | 単発 | 1000 / - | あり | `browser` |
| [`tasks.submit`](requests.md#taskssubmit) | `POST /v1/federation/tasks` | チェーン (運び方は未確定) | 1000 / 604800000 | あり | `cli` |
| [`tasks.list`](requests.md#taskslist-と-tasksget) | `GET /v1/federation/tasks` | 単発 | 1000 / - | なし | `cli`、`mcp` |
| [`tasks.get`](requests.md#taskslist-と-tasksget) | `GET /v1/federation/tasks/:id` | 単発 | 1000 / - | なし | `cli`、`mcp` |
| [`federation-sites.list`](requests.md#federation-siteslist) | `GET /v1/federation` | 単発 | 1000 / - | なし | `browser` |
| [`federation-sites.create`](requests.md#federation-sitescreate-と-federation-sitesrevoke) | `POST /v1/federation/sites` | 単発 | 1000 / - | あり | `browser` |
| [`federation-sites.revoke`](requests.md#federation-sitescreate-と-federation-sitesrevoke) | `POST /v1/federation/sites/:id/revoke` | 単発 | 1000 / - | あり | `browser` |
| [`instructions.poll`](requests.md#instructionspoll) | `GET /v1/instructions` | 単発 | 1000 / - | あり | 外のエージェント (dots、duet、muse、grok、gemini) |
| [`instructions.ack`](requests.md#instructionsack-と-instructionsresult) | `POST /v1/instructions/:id/ack` | 単発 | 1000 / - | あり | 外のエージェント |
| [`instructions.result`](requests.md#instructionsack-と-instructionsresult) | `POST /v1/instructions/:id/result` | 単発 | 1000 / - | あり | 外のエージェント |
| [`instructions.history`](requests.md#instructionshistory-と-instructionsget) | `GET /v1/instructions/history` | 単発 | 1000 / - | あり | `browser` |
| [`instructions.get`](requests.md#instructionshistory-と-instructionsget) | `GET /v1/instructions/:id` | 単発 | 1000 / - | なし | 見つからない |

### Nexus の API (42)

定義: [nexus.md](nexus.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`nexus.observations-report`](nexus.md#nexusobservations-report) | `POST /v1/nexus/observations` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.cards-report`](nexus.md#nexuscards-report) | `POST /v1/nexus/cards` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.answers-list`](nexus.md#nexusanswers-list--nexusanswers-ack) | `GET /v1/nexus/answers` | 単発 | 1000 / - | なし | `nexus` |
| [`nexus.answers-ack`](nexus.md#nexusanswers-list--nexusanswers-ack) | `POST /v1/nexus/answers/ack` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.usage-report`](nexus.md#nexususage-report) | `POST /v1/nexus/usage` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.hooks-report`](nexus.md#nexushooks-report) | `POST /v1/nexus/hooks` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.work-report`](nexus.md#nexuswork-report) | `POST /v1/nexus/work` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.proposal-submit`](nexus.md#nexusproposal-submit) | `POST /v1/nexus/proposals` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.proposal-base`](nexus.md#nexusproposal-base) | `GET /v1/nexus/proposals/base` | 単発 | 1000 / - | なし | `nexus` |
| [`nexus.proposal-results`](nexus.md#nexusproposal-results--nexusproposal-results-ack) | `GET /v1/nexus/proposals/results` | 単発 | 1000 / - | なし | `nexus` |
| [`nexus.proposal-results-ack`](nexus.md#nexusproposal-results--nexusproposal-results-ack) | `POST /v1/nexus/proposals/results/ack` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.dictionary-list`](nexus.md#nexusdictionary-list) | `GET /v1/nexus/dictionary` | 単発 | 1000 / - | あり (版の写し) | `nexus` |
| [`nexus.dictionary-get`](nexus.md#nexusdictionary-get) | `GET /v1/nexus/dictionary/:kind/:name/:version` | 単発 | 1000 / - | なし | `nexus` |
| [`nexus.dictionary-installs`](nexus.md#nexusdictionary-installs) | `POST /v1/nexus/dictionary/installs` | 単発 | 1000 / - | あり | `nexus` |
| [`nexus.observations-list`](nexus.md#nexusobservations-list) | `GET /v1/nexus/observations` | 単発 | 1000 / - | なし | 見つからない |
| [`usage.report`](nexus.md#usagereport) | `GET /v1/nexus/usage` | 単発 | 1000 / - | なし | `cli`、`mcp` |
| [`usage.overview`](nexus.md#usageoverview) | `GET /v1/cost/overview` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`usage.timeseries`](nexus.md#usagetimeseries) | `GET /v1/cost/timeseries` | 単発 | 1000 / - | なし | `browser` |
| [`usage.limit-timeseries`](nexus.md#usagelimit-timeseries--usagelimits-latest) | `GET /v1/cost/limit-timeseries` | 単発 | 1000 / - | なし | `browser` |
| [`usage.limits-latest`](nexus.md#usagelimit-timeseries--usagelimits-latest) | `GET /v1/cost/limits/latest` | 単発 | 1000 / - | なし | `browser`、使用量のウィジェットの道具 |
| [`hooks.list`](nexus.md#hookslist) | `GET /v1/harness/audit` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`work.list`](nexus.md#worklist) | `GET /v1/nexus/work` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`work.repos`](nexus.md#workrepos) | `GET /v1/work/repos` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`sessions.list`](nexus.md#sessionslist) | `GET /v1/monitor` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`sessions.conflicts`](nexus.md#sessionsconflicts) | `GET /v1/monitor/conflicts` | 単発 | 1000 / - | なし | Lictor、`cli`、`mcp` |
| [`monitor.metrics`](nexus.md#monitormetrics--monitorsession-metrics) | `GET /v1/monitor/metrics` | 単発 | 1000 / - | なし | `browser` |
| [`monitor.session-metrics`](nexus.md#monitormetrics--monitorsession-metrics) | `GET /v1/monitor/metrics/session/:id` | 単発 | 1000 / - | なし | 見つからない |
| [`machines.list`](nexus.md#machineslist) | `GET /v1/machines` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`control-sessions.list`](nexus.md#control-sessionslist) | `GET /v1/control/sessions` | 単発 | 1000 / - | なし | `browser` |
| [`changes.list`](nexus.md#changeslist--changesget) | `GET /v1/dictionary-proposals` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`changes.get`](nexus.md#changeslist--changesget) | `GET /v1/dictionary-proposals/:id` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`changes.accept`](nexus.md#changesaccept--changesreject) | `POST /v1/dictionary-proposals/:id/accept` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`changes.reject`](nexus.md#changesaccept--changesreject) | `POST /v1/dictionary-proposals/:id/reject` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`shared-memories.list`](nexus.md#shared-memorieslist--shared-memoriesversions) | `GET /v1/shared-memories` | 単発 | 1000 / - | なし | 見つからない |
| [`shared-memories.versions`](nexus.md#shared-memorieslist--shared-memoriesversions) | `GET /v1/shared-memories/:key` | 単発 | 1000 / - | なし | 見つからない |
| [`shared-memories.remove`](nexus.md#shared-memoriesremove) | `DELETE /v1/shared-memories/:key` | 単発 | 1000 / - | あり | 見つからない |
| [`chat-sessions.list`](nexus.md#chat-sessionslist) | `GET /v1/chat/sessions` | 単発 | 1000 / - | なし | `browser` |
| [`chat-sessions.read`](nexus.md#chat-sessionsread) | `GET /v1/chat/sessions/:site/:run` | 単発 | 1000 / - | あり (見始める) | `browser` |
| [`chat-sessions.send`](nexus.md#chat-sessionssend--chat-sessionsreply--chat-sessionscontrol) | `POST /v1/chat/sessions/:site/:run/messages` | チェーン (運び方は未確定) | 1000 / 30000 | あり | `browser` |
| [`chat-sessions.reply`](nexus.md#chat-sessionssend--chat-sessionsreply--chat-sessionscontrol) | `POST /v1/chat/sessions/:site/:run/replies` | チェーン (運び方は未確定) | 1000 / 30000 | あり | `browser` |
| [`chat-sessions.control`](nexus.md#chat-sessionssend--chat-sessionsreply--chat-sessionscontrol) | `POST /v1/chat/sessions/:site/:run/control` | チェーン (運び方は未確定) | 1000 / 30000 | あり | `browser` |
| [`chat-requests.get`](nexus.md#chat-requestsget) | `GET /v1/chat/requests/:request_id` | 単発 | 1000 / - | なし | `browser` |

### 連合の WebSocket (20)

定義: [federation-socket.md](federation-socket.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`link.hello`](federation-socket.md#linkhello) | `hello` ← | 単発 (`welcome` か `error`) | 1000 / - | あり | `nexus`、専用ランナー |
| [`link.welcome`](federation-socket.md#linkwelcome) | `welcome` → | 単発 (`hello` の答え) | 1000 / - | なし | 同上 |
| [`link.error`](federation-socket.md#linkerror) | `error` → | 単発 (知らせだけ) | 1000 / - | なし | 同上 |
| [`task.claim`](federation-socket.md#taskclaim) | `task-claim` ← | 単発 (`task-assign`) | 1000 / - | あり | 同上 |
| [`task.assign`](federation-socket.md#taskassign) | `task-assign` → | チェーン (運び方は未確定) | 1000 / 604800000 | あり | 同上 |
| [`task.heartbeat`](federation-socket.md#taskheartbeat) | `task-heartbeat` ← | 単発 (`task-lease`) | 1000 / - | あり | 同上 |
| [`task.lease`](federation-socket.md#taskheartbeat) | `task-lease` → | 単発 (`task-heartbeat` の答え) | 1000 / - | なし | 同上 |
| [`task.verdict`](federation-socket.md#taskverdict) | `task-verdict` ← | 単発 (`task-result-ack`) | 1000 / - | あり | 同上 |
| [`task.result`](federation-socket.md#taskresult) | `task-result` ← | 単発 (`task-result-ack`) | 1000 / - | あり | 同上 |
| [`task.result-ack`](federation-socket.md#taskresult-ack) | `task-result-ack` → | 単発 (上の 2 つの答え) | 1000 / - | なし | 同上 |
| [`chat.watch`](federation-socket.md#chatwatch--chatunwatch) | `chat-watch` → | 単発 (`chat-snapshot` か `chat-closed`、上限 10 秒) | 1000 / - | なし | `nexus` |
| [`chat.unwatch`](federation-socket.md#chatwatch--chatunwatch) | `chat-unwatch` → | 単発 (答えなし) | 1000 / - | なし | `nexus` |
| [`chat.send`](federation-socket.md#chatsend--chatreply--chatcontrol) | `chat-send` → | チェーン (運び方は未確定) | 1000 / 30000 | あり | `nexus` |
| [`chat.reply`](federation-socket.md#chatsend--chatreply--chatcontrol) | `chat-reply` → | チェーン (運び方は未確定) | 1000 / 30000 | あり | `nexus` |
| [`chat.control`](federation-socket.md#chatsend--chatreply--chatcontrol) | `chat-control` → | チェーン (運び方は未確定) | 1000 / 30000 | あり | `nexus` |
| [`chat.snapshot`](federation-socket.md#chatsnapshot--chatmessages--chatclosed) | `chat-snapshot` ← | 単発 (答えなし) | 1000 / - | あり (メモリだけ) | `nexus` |
| [`chat.messages`](federation-socket.md#chatsnapshot--chatmessages--chatclosed) | `chat-messages` ← | 単発 (答えなし) | 1000 / - | あり (メモリだけ) | `nexus` |
| [`chat.closed`](federation-socket.md#chatsnapshot--chatmessages--chatclosed) | `chat-closed` ← | 単発 (答えなし) | 1000 / - | あり (メモリだけ) | `nexus` |
| [`chat.ack`](federation-socket.md#chatack) | `chat-ack` ← | 単発 (答えなし) | 1000 / - | あり (メモリだけ) | `nexus` |
| [`link.usage-report`](federation-socket.md#linkusage-report) | `usage-report` ← | 廃止 | - | なし | 古い拠点 |

### 組織と名簿の API (57)

定義: [organization.md](organization.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`teams.departments`](organization.md#teamsdepartments) | `GET /v1/departments` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`departments.get`](organization.md#departmentsget) | `GET /v1/departments/:id` | 単発 | 1000 / - | なし | 見つからない |
| [`departments.create`](organization.md#departmentscreate) | `POST /v1/departments` | 単発 | 1000 / - | あり | `browser` |
| [`departments.update`](organization.md#departmentsupdate) | `PATCH /v1/departments/:id` | 単発 | 1000 / - | あり | `browser` |
| [`departments.archive`](organization.md#departmentsarchive-と-departmentsrestore) | `POST /v1/departments/:id/archive` | 単発 | 1000 / - | あり | `browser` |
| [`departments.restore`](organization.md#departmentsarchive-と-departmentsrestore) | `POST /v1/departments/:id/restore` | 単発 | 1000 / - | あり | `browser` |
| [`teams.list`](organization.md#teamslist) | `GET /v1/teams` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp`、`actio` |
| [`teams.create`](organization.md#teamscreate-と-teamsupdate) | `POST /v1/teams` | 単発 | 1000 / - | あり | `browser` |
| [`teams.update`](organization.md#teamscreate-と-teamsupdate) | `PATCH /v1/teams/:id` | 単発 | 1000 / - | あり | `browser` |
| [`teams.suspend`](organization.md#teamssuspend-と-teamsresume) | `POST /v1/teams/:id/suspend` | 単発 | 1000 / - | あり | 見つからない |
| [`teams.resume`](organization.md#teamssuspend-と-teamsresume) | `POST /v1/teams/:id/resume` | 単発 | 1000 / - | あり | 見つからない |
| [`teams.assign-role`](organization.md#teamsassign-role) | `POST /v1/teams/:id/role-assignments` | チェーン (運び方は未確定) | 1000 / 900000 | あり | 見つからない |
| [`teams.assign-role-by-tag`](organization.md#teamsassign-role-by-tag) | `POST /v1/teams/:id/role-assignments/by-tag` | チェーン (運び方は未確定) | 1000 / 1800000 | あり | 見つからない |
| [`teams.post-card`](organization.md#teamspost-card) | `POST /v1/teams/:id/cards` | チェーン (運び方は未確定) | 1000 / 120000 | あり | `actio`、AI セッション (朝礼などの委託の文) |
| [`teams.discussion-attachments`](organization.md#teamsdiscussion-attachments) | `GET /v1/teams/:id/discussion/messages/:messageId/attachments` | チェーン (運び方は未確定) | 1000 / 420000 | あり | AI セッション (スキル `discord-notion-sync`) |
| [`teams.cost`](organization.md#teamscost) | `GET /v1/teams/:id/cost` | 単発 | 1000 / - | なし | `browser`、AI セッション (委託の文) |
| [`requester-profiles.list`](organization.md#requester-profileslist) | `GET /v1/requester-profiles` | 単発 | 1000 / - | なし | `browser` |
| [`requester-profiles.put`](organization.md#requester-profilesput) | `PUT /v1/requester-profiles` | 単発 | 1000 / - | あり | `browser` |
| [`requester-profiles.delete`](organization.md#requester-profilesdelete) | `DELETE /v1/requester-profiles/:id` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.list`](organization.md#subsidiarieslist) | `GET /v1/subsidiaries` | 単発 | 1000 / - | なし | `browser` |
| [`subsidiaries.get`](organization.md#subsidiariesget) | `GET /v1/subsidiaries/:id` | 単発 | 1000 / - | なし | `browser` |
| [`subsidiaries.create`](organization.md#subsidiariescreate) | `POST /v1/subsidiaries` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.update`](organization.md#subsidiariesupdate) | `PATCH /v1/subsidiaries/:id` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.delete`](organization.md#subsidiariesdelete) | `DELETE /v1/subsidiaries/:id` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.set-deploy-notify`](organization.md#subsidiariesset-deploy-notify-と-subsidiariesset-deploy-projects) | `PUT /v1/subsidiaries/:id/deploy-notify` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.set-deploy-projects`](organization.md#subsidiariesset-deploy-notify-と-subsidiariesset-deploy-projects) | `PUT /v1/subsidiaries/:id/deploy-notify-projects` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.requests`](organization.md#subsidiariesrequests) | `GET /v1/subsidiaries/:id/requests` | 単発 | 1000 / - | なし | 見つからない |
| [`subsidiaries.locks`](organization.md#subsidiarieslockssubsidiarieslocksubsidiariesunlock) | `GET /v1/subsidiaries/:id/locks` | 単発 | 1000 / - | なし | 見つからない |
| [`subsidiaries.lock`](organization.md#subsidiarieslockssubsidiarieslocksubsidiariesunlock) | `POST /v1/subsidiaries/:id/locks` | 単発 | 1000 / - | あり | 見つからない |
| [`subsidiaries.unlock`](organization.md#subsidiarieslockssubsidiarieslocksubsidiariesunlock) | `DELETE /v1/subsidiaries/:id/locks/:platform/:userId` | 単発 | 1000 / - | あり | `browser` |
| [`subsidiaries.start`](organization.md#subsidiariesstartsubsidiariesstopsubsidiariesrestart) | `POST /v1/subsidiaries/:id/start` | 単発 | 1000 / - | なし | `browser` |
| [`subsidiaries.stop`](organization.md#subsidiariesstartsubsidiariesstopsubsidiariesrestart) | `POST /v1/subsidiaries/:id/stop` | 単発 | 1000 / - | なし | `browser` |
| [`subsidiaries.restart`](organization.md#subsidiariesstartsubsidiariesstopsubsidiariesrestart) | `POST /v1/subsidiaries/:id/restart` | 単発 | 1000 / - | なし | `browser` |
| [`subsidiaries.discord-channels`](organization.md#subsidiariesdiscord-channels) | `GET /v1/subsidiaries/:id/discord/channels` | 単発 (外の応答待ち、上限 45 秒) | 1000 / - | なし | 見つからない |
| [`subsidiaries.discord-messages`](organization.md#subsidiariesdiscord-messages) | `GET /v1/subsidiaries/:id/discord/channels/:channelId/messages` | 単発 (外の応答待ち、上限 90 秒) | 1000 / - | なし | 見つからない |
| [`teams.staff`](organization.md#teamsstaff) | `GET /v1/staff` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`staff.create`](organization.md#staffcreate) | `POST /v1/staff` | 単発 | 1000 / - | あり | `browser` |
| [`staff.update`](organization.md#staffupdate) | `PATCH /v1/staff/:platform/:userId` | 単発 | 1000 / - | あり | `browser` |
| [`staff.delete`](organization.md#staffdelete) | `DELETE /v1/staff/:platform/:userId` | 単発 | 1000 / - | あり | `browser` |
| [`projects.list`](organization.md#projectslist) | `GET /v1/project-codes` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp`、`anatomia` |
| [`projects.origin`](organization.md#projectsorigin) | `GET /v1/project-codes/:code/origin` | 単発 | 1000 / - | なし | `cli`、`mcp`、`revisor` |
| [`projects.admin-list`](organization.md#projectsadmin-list) | `GET /v1/project-codes/admin` | 単発 | 1000 / - | あり (写しの直し) | `browser`、`actio` |
| [`projects.register`](organization.md#projectsregister) | `POST /v1/project-codes` | チェーン (運び方は未確定) | 1000 / 20000 | あり | `browser` |
| [`projects.update`](organization.md#projectsupdate) | `PATCH /v1/project-codes/:code` | 単発 (`repo_path` を渡すと git、上限 15 秒) | 1000 / - | あり | `browser` |
| [`projects.delete`](organization.md#projectsdelete) | `DELETE /v1/project-codes/:code` | 単発 | 1000 / - | あり | `browser` |
| [`projects.set-teams`](organization.md#projectsset-teams-と-projectsset-subsidiaries) | `PUT /v1/project-codes/:code/team` | 単発 | 1000 / - | あり | `browser` |
| [`projects.set-subsidiaries`](organization.md#projectsset-teams-と-projectsset-subsidiaries) | `PUT /v1/project-codes/:code/subsidiary` | 単発 | 1000 / - | あり | `browser` |
| [`projects.set-issue-workflow`](organization.md#projectsset-issue-workflow-と-projectsset-public-issues) | `PUT /v1/project-codes/:code/github-issue-workflow` | 単発 | 1000 / - | あり | `browser` |
| [`projects.set-public-issues`](organization.md#projectsset-issue-workflow-と-projectsset-public-issues) | `PUT /v1/project-codes/:code/public-issues` | 単発 | 1000 / - | あり | `browser` |
| [`projects.revisor-tests`](organization.md#projectsrevisor-tests) | `GET /v1/project-codes/:code/revisor-tests` | 単発 (外の応答待ち、上限 10 秒) | 1000 / - | なし | `browser` |
| [`projects.set-revisor-workflow`](organization.md#projectsset-revisor-workflow) | `PUT /v1/project-codes/:code/revisor-workflow` | チェーン (運び方は未確定) | 1000 / 25000 | あり | `browser` |
| [`projects.add-revisor-test`](organization.md#projectsadd-revisor-test-と-projectsremove-revisor-test) | `POST /v1/project-codes/:code/revisor-tests` | チェーン (運び方は未確定) | 1000 / 25000 | あり | `browser` |
| [`projects.remove-revisor-test`](organization.md#projectsadd-revisor-test-と-projectsremove-revisor-test) | `DELETE /v1/project-codes/:code/revisor-tests/:name` | チェーン (運び方は未確定) | 1000 / 25000 | あり | `browser` |
| [`private-channels.request`](organization.md#private-channelsrequest) | `POST /v1/discord/private-channels` | チェーン (運び方は未確定) | 1000 / 300000 | あり | 見つからない |
| [`private-channels.get`](organization.md#private-channelsget) | `GET /v1/discord/private-channels/:id` | 単発 | 1000 / - | なし | 見つからない |
| [`privacy.export`](organization.md#privacyexport) | `GET /v1/privacy/people/:platform/:userId` | 単発 | 1000 / - | なし | 見つからない |
| [`privacy.erase`](organization.md#privacyerase) | `DELETE /v1/privacy/people/:platform/:userId` | 単発 | 1000 / - | あり | 見つからない |

### 辞書と差し込みの API (55)

定義: [dictionary.md](dictionary.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`rules.list`](dictionary.md#ruleslist) | `GET /v1/harness-rules` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`rules.create`](dictionary.md#rulescreate) | `POST /v1/harness-rules` | 単発 | 1000 / - | あり | `browser` |
| [`rules.update`](dictionary.md#rulesupdate-と-rulesdelete) | `PATCH /v1/harness-rules/:id` | 単発 | 1000 / - | あり | `browser` |
| [`rules.delete`](dictionary.md#rulesupdate-と-rulesdelete) | `DELETE /v1/harness-rules/:id` | 単発 | 1000 / - | あり | `browser` |
| [`operation-rules.list`](dictionary.md#operation-ruleslist) | `GET /v1/rules` | 単発 | 1000 / - | なし | `browser` |
| [`operation-rules.create`](dictionary.md#operation-rulescreate) | `PUT /v1/rules` | 単発 | 1000 / - | あり | `browser` |
| [`operation-rules.update`](dictionary.md#operation-rulesupdate) | `PATCH /v1/rules/:id` | 単発 | 1000 / - | あり | `browser` |
| [`operation-rules.delete`](dictionary.md#operation-rulesdelete) | `DELETE /v1/rules/:id` | 単発 | 1000 / - | あり | 見つからない |
| [`operation-rules.toggle`](dictionary.md#operation-rulestoggle) | `POST /v1/rules/:id/toggle` | 単発 | 1000 / - | あり | `browser` |
| [`operation-rules.rollback`](dictionary.md#operation-rulesrollback) | `POST /v1/rules/:id/rollback` | 単発 | 1000 / - | あり | `browser` |
| [`operation-rules.versions`](dictionary.md#operation-rulesversionsoperation-ruleslogoperation-rulesevent-kinds) | `GET /v1/rules/:id/versions` | 単発 | 1000 / - | なし | `browser` |
| [`operation-rules.log`](dictionary.md#operation-rulesversionsoperation-ruleslogoperation-rulesevent-kinds) | `GET /v1/rules/log` | 単発 | 1000 / - | なし | 見つからない |
| [`operation-rules.event-kinds`](dictionary.md#operation-rulesversionsoperation-ruleslogoperation-rulesevent-kinds) | `GET /v1/rules/event-kinds` | 単発 | 1000 / - | なし | 見つからない |
| [`skills.list`](dictionary.md#skillslist-と-skillshistory) | `GET /v1/skills` | 単発 | 1000 / - | なし | `browser` |
| [`skills.history`](dictionary.md#skillslist-と-skillshistory) | `GET /v1/skills/history` | 単発 | 1000 / - | なし | `browser` |
| [`skills.catalog`](dictionary.md#skillscatalog-と-skillsrefresh) | `GET /v1/skills/catalog` | 単発 | 1000 / - | なし | `browser` |
| [`skills.refresh`](dictionary.md#skillscatalog-と-skillsrefresh) | `POST /v1/skills/refresh` | 単発 | 1000 / - | あり (写しの取り直し) | `browser` |
| [`skills.snapshot`](dictionary.md#skillssnapshot) | `POST /v1/skills/snapshot` | 単発 | 1000 / - | あり | 見つからない |
| [`dictionary.list`](dictionary.md#dictionarylist) | `GET /v1/dictionary` | 単発 | 1000 / - | あり (写しの版) | `browser`、`cli`、`mcp` |
| [`dictionary.installs`](dictionary.md#dictionaryinstalls) | `GET /v1/dictionary/installs` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`dictionary.get`](dictionary.md#dictionaryget) | `GET /v1/dictionary/:kind/:name` | 単発 | 1000 / - | あり (写しの版) | `cli`、`mcp` |
| [`dictionary.version`](dictionary.md#dictionaryversion) | `GET /v1/dictionary/:kind/:name/versions/:version` | 単発 | 1000 / - | なし | 見つからない |
| [`dictionary.put`](dictionary.md#dictionaryput) | `PUT /v1/dictionary/:kind/:name` | 単発 | 1000 / - | あり | `cli` |
| [`dictionary.delete`](dictionary.md#dictionarydelete) | `DELETE /v1/dictionary/:kind/:name` | 単発 | 1000 / - | あり | 見つからない |
| [`dictionary.restore`](dictionary.md#dictionaryrestore) | `POST /v1/dictionary/:kind/:name/restore` | 単発 | 1000 / - | あり | `cli` |
| [`inject-manuals.list`](dictionary.md#inject-manualslist-と-inject-manualsput) | `GET /v1/admin/inject-manuals` | 単発 | 1000 / - | なし | `browser` |
| [`inject-manuals.put`](dictionary.md#inject-manualslist-と-inject-manualsput) | `PUT /v1/admin/inject-manuals/:kind` | 単発 | 1000 / - | あり | `browser` |
| [`inject-sources.list`](dictionary.md#inject-sourceslist-と-inject-sourcesget) | `GET /v1/admin/inject-sources` | 単発 | 1000 / - | なし | `browser` |
| [`inject-sources.get`](dictionary.md#inject-sourceslist-と-inject-sourcesget) | `GET /v1/admin/inject-sources/:id` | 単発 | 1000 / - | なし | `browser`、TS 版の `cc` 道具 |
| [`inject-sources.put`](dictionary.md#inject-sourcesput-と-inject-sourcesrestore) | `PUT /v1/admin/inject-sources/:id` | 単発 | 1000 / - | あり | `browser`、TS 版の `cc` 道具 |
| [`inject-sources.restore`](dictionary.md#inject-sourcesput-と-inject-sourcesrestore) | `POST /v1/admin/inject-sources/:id/restore` | 単発 | 1000 / - | あり | `browser` |
| [`inject-sources.history`](dictionary.md#inject-sourceshistory-と-inject-sourceshistory-version) | `GET /v1/admin/inject-sources/:id/history` | 単発 | 1000 / - | あり (今の文の版) | `browser` |
| [`inject-sources.history-version`](dictionary.md#inject-sourceshistory-と-inject-sourceshistory-version) | `GET /v1/admin/inject-sources/:id/history/:version` | 単発 | 1000 / - | なし | `browser` |
| [`inject-sources.restore-version`](dictionary.md#inject-sourcesrestore-version-と-inject-sourcesresolve-file-outcome) | `POST /v1/admin/inject-sources/:id/history/:version/restore` | 単発 | 1000 / - | あり | `browser` |
| [`inject-sources.resolve-file-outcome`](dictionary.md#inject-sourcesrestore-version-と-inject-sourcesresolve-file-outcome) | `POST /v1/admin/inject-sources/:id/history/file-outcome/resolve` | 単発 | 1000 / - | あり | `browser` |
| [`use-cases.list`](dictionary.md#use-caseslistuse-casesformatsuse-casesget) | `GET /v1/use-cases` | 単発 | 1000 / - | なし | `browser` |
| [`use-cases.formats`](dictionary.md#use-caseslistuse-casesformatsuse-casesget) | `GET /v1/use-cases/formats` | 単発 | 1000 / - | なし | `browser` |
| [`use-cases.get`](dictionary.md#use-caseslistuse-casesformatsuse-casesget) | `GET /v1/use-cases/:id` | 単発 | 1000 / - | なし | 見つからない |
| [`use-cases.create`](dictionary.md#use-casescreate-と-use-casesupdate) | `POST /v1/use-cases` | 単発 | 1000 / - | あり | `browser` |
| [`use-cases.update`](dictionary.md#use-casescreate-と-use-casesupdate) | `PATCH /v1/use-cases/:id` | 単発 | 1000 / - | あり | `browser` |
| [`use-cases.archive`](dictionary.md#use-casesarchiveuse-casesrestoreuse-casesdelete) | `POST /v1/use-cases/:id/archive` | 単発 | 1000 / - | あり | `browser` |
| [`use-cases.restore`](dictionary.md#use-casesarchiveuse-casesrestoreuse-casesdelete) | `POST /v1/use-cases/:id/restore` | 単発 | 1000 / - | あり | `browser` |
| [`use-cases.delete`](dictionary.md#use-casesarchiveuse-casesrestoreuse-casesdelete) | `DELETE /v1/use-cases/:id` | 単発 | 1000 / - | あり | `browser` |
| [`corrections.list`](dictionary.md#correctionslist) | `GET /v1/use-cases/:id/corrections` | 単発 | 1000 / - | なし | `browser` |
| [`corrections.create`](dictionary.md#correctionscreatecorrectionsupdatecorrectionsdelete) | `POST /v1/use-cases/:id/corrections` | 単発 | 1000 / - | あり | `browser` |
| [`corrections.update`](dictionary.md#correctionscreatecorrectionsupdatecorrectionsdelete) | `PATCH /v1/use-cases/:id/corrections/:correctionId` | 単発 | 1000 / - | あり | `browser` |
| [`corrections.delete`](dictionary.md#correctionscreatecorrectionsupdatecorrectionsdelete) | `DELETE /v1/use-cases/:id/corrections/:correctionId` | 単発 | 1000 / - | あり | `browser` |
| [`setup.get`](dictionary.md#setupget) | `GET /v1/setup` | 単発 | 1000 / - | なし | `browser` |
| [`developer-tools.catalog`](dictionary.md#developer-toolscatalog-と-developer-toolscommands) | `GET /v1/developer-tools/catalog` | 単発 | 1000 / - | なし | `browser`、AI セッション (スキル `cc-development-tools`) |
| [`developer-tools.commands`](dictionary.md#developer-toolscatalog-と-developer-toolscommands) | `GET /v1/developer-tools/commands` | 単発 | 1000 / - | なし | `browser` |
| [`developer-tools.scripts`](dictionary.md#developer-toolsscripts-と-developer-toolsscript-projects) | `GET /v1/developer-tools/scripts` | 単発 | 1000 / - | なし | `browser` |
| [`developer-tools.script-projects`](dictionary.md#developer-toolsscripts-と-developer-toolsscript-projects) | `GET /v1/developer-tools/scripts/projects` | 単発 | 1000 / - | なし | `browser` |
| [`library.list`](dictionary.md#librarylistlibrarycontentlibraryarchived) | `GET /v1/library` | 単発 | 1000 / - | なし | `browser` |
| [`library.content`](dictionary.md#librarylistlibrarycontentlibraryarchived) | `GET /v1/library/content` | 単発 | 1000 / - | なし | `browser` |
| [`library.archived`](dictionary.md#librarylistlibrarycontentlibraryarchived) | `GET /v1/library/archived` | 単発 | 1000 / - | なし | `browser` |

### 作業の運営の API (54)

定義: [operations.md](operations.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`taskflow.overview`](operations.md#taskflowoverview) | `GET /v1/taskflow/overview` | 単発 | 1000 / - | なし | `browser` `cli` `mcp` |
| [`taskflow.triage`](operations.md#taskflowtriage) | `GET /v1/admin/taskflow-triage` | 単発 | 1000 / - | なし | `cli` `mcp`、管制カードのリンク |
| [`taskflow.triage-run`](operations.md#taskflowtriage-run) | `POST /v1/admin/taskflow-triage/run` | チェーン (運び方は未確定) | 1000 / 900000 | あり | 見つからない (毎日の見回りが同じ処理を呼ぶ) |
| [`taskflow.confirmations`](operations.md#taskflowconfirmations) | `GET /v1/admin/taskflow-confirmations` | 単発 | 1000 / - | なし | `browser` |
| [`taskflow.confirmation-page`](operations.md#taskflowconfirmation-page) | `GET /v1/admin/taskflow-confirmations/:date/projects/:project` | 単発 | 1000 / - | なし | `browser` |
| [`taskflow.confirmation-submit`](operations.md#taskflowconfirmation-submit) | `POST /v1/admin/taskflow-confirmations/:date/projects/:project` | チェーン (運び方は未確定) | 1000 / 900000 | あり | `browser` |
| [`sprints.list`](operations.md#sprintslist) | `GET /v1/control/sprints` | 単発 | 1000 / - | なし | `browser` `cli` `mcp` |
| [`sprint-dialogues.get`](operations.md#sprint-dialoguesget) | `GET /v1/sprint-dialogues/:key` | 単発 | 1000 / - | なし | 見つからない |
| [`sprint-dialogues.publish`](operations.md#sprint-dialoguespublish) | `PUT /v1/sprint-dialogues/:key` | 単発 | 1000 / - | あり | Actio |
| [`sprint-dialogues.events`](operations.md#sprint-dialoguesevents) | `GET /v1/sprint-dialogues/events` | 単発 | 1000 / - | なし | Actio |
| [`sprint-dialogues.ack`](operations.md#sprint-dialoguesack) | `POST /v1/sprint-dialogues/events/:id/ack` | 単発 | 1000 / - | あり | Actio |
| [`jobs.list`](operations.md#jobslist) | `GET /v1/admin/cron-jobs` | 単発 | 1000 / - | なし | `browser` `cli` `mcp` |
| [`jobs.set-agent`](operations.md#jobsset-agent) | `PUT /v1/admin/cron-jobs/:name/agent` | 単発 | 1000 / - | あり | `browser` |
| [`jobs.fallback`](operations.md#jobsfallback--jobsset-fallback) | `GET /v1/admin/cron-jobs-agent-fallback` | 単発 | 1000 / - | なし | `browser` |
| [`jobs.set-fallback`](operations.md#jobsfallback--jobsset-fallback) | `PUT /v1/admin/cron-jobs-agent-fallback` | 単発 | 1000 / - | あり | `browser` |
| [`auto-loop.status`](operations.md#auto-loopstatus) | `GET /v1/admin/auto-loop` | 単発 | 1000 / - | なし | `browser` `cli` `mcp` |
| [`auto-loop.project`](operations.md#auto-loopproject--auto-loopcategory--auto-loopstampede) | `PUT /v1/admin/auto-loop/:code` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`auto-loop.category`](operations.md#auto-loopproject--auto-loopcategory--auto-loopstampede) | `PUT /v1/admin/auto-loop/categories/toggle` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`auto-loop.stampede`](operations.md#auto-loopproject--auto-loopcategory--auto-loopstampede) | `PUT /v1/admin/auto-loop/mode/stampede` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`cases.list`](operations.md#caseslist) | `GET /v1/director/cases` | 単発 | 1000 / - | なし | `browser` `cli` `mcp` |
| [`cases.get`](operations.md#casesget) | `GET /v1/director/cases/:id` | 単発 | 1000 / - | なし | `cli` `mcp` |
| [`cases.issue-signals`](operations.md#casesissue-signals) | `GET /v1/director/issue-signals` | 単発 | 1000 / - | なし | 見つからない |
| [`cases.create`](operations.md#casescreate) | `POST /v1/director/cases` | 単発 | 1000 / - | あり | `cli` `mcp` |
| [`cases.add-step`](operations.md#casesadd-step) | `POST /v1/director/cases/:id/steps` | 単発 | 1000 / - | あり | 見つからない |
| [`cases.update-step`](operations.md#casesupdate-step) | `PATCH /v1/director/cases/:id/steps/:step` | 単発 | 1000 / - | あり | `cli` `mcp` |
| [`cases.request-decision`](operations.md#casesrequest-decision) | `POST /v1/director/cases/:id/steps/:step/decisions` | 単発 | 1000 / - | あり | 見つからない |
| [`cases.submit-plan`](operations.md#casessubmit-plan) | `POST /v1/director/cases/:id/plan` | 単発 | 1000 / - | あり | 見つからない |
| [`cases.decide-plan`](operations.md#casesdecide-plan) | `POST /v1/director/cases/:id/plan/action` | 単発 | 1000 / - | あり | `cli` |
| [`goals.list`](operations.md#goalslist--goalsget--goalsday) | `GET /v1/daily-goals` | 単発 | 1000 / - | なし | `cli` `mcp` |
| [`goals.get`](operations.md#goalslist--goalsget--goalsday) | `GET /v1/daily-goals/:id` | 単発 | 1000 / - | なし | `cli` `mcp` |
| [`goals.day`](operations.md#goalslist--goalsget--goalsday) | `GET /v1/daily-goals/days/:date` | 単発 | 1000 / - | なし | 見つからない |
| [`knowledge.channels`](operations.md#knowledgechannels--knowledgewatch--knowledgeauto-receive) | `GET /v1/admin/knowledge-channels` | 単発 | 1000 / - | なし | `browser` |
| [`knowledge.watch`](operations.md#knowledgechannels--knowledgewatch--knowledgeauto-receive) | `POST /v1/admin/knowledge-channels` | 単発 | 1000 / - | あり | `browser` |
| [`knowledge.auto-receive`](operations.md#knowledgechannels--knowledgewatch--knowledgeauto-receive) | `PUT /v1/admin/knowledge-channels/auto-receive` | 単発 | 1000 / - | あり | `browser` |
| [`knowledge.review`](operations.md#knowledgereview--knowledgedocument) | `GET /v1/knowledge-flow/review` | 単発 | 1000 / - | なし | `browser` |
| [`knowledge.articles`](operations.md#knowledgearticles) | `GET /v1/knowledge-flow/articles` | 単発 | 1000 / - | なし | `cli` `mcp` `browser` |
| [`knowledge.document`](operations.md#knowledgereview--knowledgedocument) | `GET /v1/knowledge-flow/articles/:id/<資料>.md` | 単発 | 1000 / - | なし | `browser` |
| [`knowledge.adopt`](operations.md#knowledgeadopt--knowledgeskip--knowledgeskill--knowledgeretry) | `POST /v1/knowledge-flow/articles/:id/adopt` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`knowledge.skip`](operations.md#knowledgeadopt--knowledgeskip--knowledgeskill--knowledgeretry) | `POST /v1/knowledge-flow/articles/:id/skip` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`knowledge.skill`](operations.md#knowledgeadopt--knowledgeskip--knowledgeskill--knowledgeretry) | `POST /v1/knowledge-flow/articles/:id/skill` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`knowledge.retry`](operations.md#knowledgeadopt--knowledgeskip--knowledgeskill--knowledgeretry) | `POST /v1/knowledge-flow/articles/:id/retry` | 単発 | 1000 / - | あり | `browser` `cli` |
| [`knowledge.retry-delivery`](operations.md#knowledgeretry-delivery) | `POST /v1/knowledge-flow/deliveries/:seq/retry` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.workflow`](operations.md#reactionsworkflow--reactionsset-workflow) | `GET /v1/admin/reaction-workflow` | 単発 | 1000 / - | なし | `browser` |
| [`reactions.set-workflow`](operations.md#reactionsworkflow--reactionsset-workflow) | `PUT /v1/admin/reaction-workflow` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.mappings`](operations.md#reactionsmappings--reactionsset-mapping--reactionsremove-mapping) | `GET /v1/admin/reaction-mappings` | 単発 | 1000 / - | なし | `browser` |
| [`reactions.set-mapping`](operations.md#reactionsmappings--reactionsset-mapping--reactionsremove-mapping) | `PUT /v1/admin/reaction-mappings` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.remove-mapping`](operations.md#reactionsmappings--reactionsset-mapping--reactionsremove-mapping) | `DELETE /v1/admin/reaction-mappings/:emoji` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.policies`](operations.md#reactionspolicies--reactionsset-policy) | `GET /v1/admin/reaction-action-policies` | 単発 | 1000 / - | なし | `browser` |
| [`reactions.set-policy`](operations.md#reactionspolicies--reactionsset-policy) | `PUT /v1/admin/reaction-action-policies` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.skills`](operations.md#reactionsskills--reactionsassign-skill--reactionsunassign-skill--reactionsinstall-presets--reactionsmigrate-builtin) | `GET /v1/admin/reaction-skill-workflows` | 単発 | 1000 / - | なし | `browser` |
| [`reactions.assign-skill`](operations.md#reactionsskills--reactionsassign-skill--reactionsunassign-skill--reactionsinstall-presets--reactionsmigrate-builtin) | `PUT /v1/admin/reaction-skill-workflows` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.unassign-skill`](operations.md#reactionsskills--reactionsassign-skill--reactionsunassign-skill--reactionsinstall-presets--reactionsmigrate-builtin) | `DELETE /v1/admin/reaction-skill-workflows/:emoji` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.install-presets`](operations.md#reactionsskills--reactionsassign-skill--reactionsunassign-skill--reactionsinstall-presets--reactionsmigrate-builtin) | `POST /v1/admin/reaction-skill-workflows/presets` | 単発 | 1000 / - | あり | `browser` |
| [`reactions.migrate-builtin`](operations.md#reactionsskills--reactionsassign-skill--reactionsunassign-skill--reactionsinstall-presets--reactionsmigrate-builtin) | `POST /v1/reaction-workflow/migrate-builtin` | 単発 | 1000 / - | あり | `browser` |

### マネジメントとバグバウンティの API (45)

定義: [management.md](management.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`management.missions`](management.md#managementmissions) | `GET /v1/admin/management/missions` | 単発 | 1000 / - | なし | `browser` |
| [`management.create-mission`](management.md#managementcreate-mission--managementupdate-mission) | `POST /v1/admin/management/missions` | 単発 | 1000 / - | あり | `browser` |
| [`management.update-mission`](management.md#managementcreate-mission--managementupdate-mission) | `PATCH /v1/admin/management/missions/:id` | 単発 | 1000 / - | あり | `browser` |
| [`management.stop-mission`](management.md#managementstop-mission--managementresume-mission--managementrotate-token) | `POST /v1/admin/management/missions/:id/stop` | 単発 | 1000 / - | あり | `browser` |
| [`management.resume-mission`](management.md#managementstop-mission--managementresume-mission--managementrotate-token) | `POST /v1/admin/management/missions/:id/resume` | 単発 | 1000 / - | あり | `browser` |
| [`management.rotate-token`](management.md#managementstop-mission--managementresume-mission--managementrotate-token) | `POST /v1/admin/management/missions/:id/token` | 単発 | 1000 / - | あり | `browser` |
| [`management.requests`](management.md#managementrequests) | `GET /v1/admin/management/requests` | 単発 | 1000 / - | なし | `browser` |
| [`management.request-action`](management.md#managementrequest-action) | `POST /v1/admin/management/requests/:id/<操作>` | 単発 | 1000 / - | あり | `browser` |
| [`management.deliveries`](management.md#managementdeliveries--managementrecord-delivery) | `GET /v1/admin/management/deliveries` | 単発 | 1000 / - | あり | 見つからない (TS 版の Discord bot) |
| [`management.record-delivery`](management.md#managementdeliveries--managementrecord-delivery) | `POST /v1/admin/management/requests/:id/delivery` | 単発 | 1000 / - | あり | 見つからない (TS 版の Discord bot) |
| [`management.ingest-event`](management.md#managementingest-event) | `POST /v1/management/events` | 単発 | 1000 / - | あり | Actio、Praeforma |
| [`management.record-outcome`](management.md#managementrecord-outcome) | `POST /v1/management/requests/:id/outcome` | 単発 | 1000 / - | あり | 見つからない (TS 版の指示文が AI のセッションに呼ばせる) |
| [`management.context`](management.md#managementcontext--managementchanges) | `GET /v1/management/context` | 単発 | 1000 / - | なし | `mcp` (管理用) |
| [`management.changes`](management.md#managementcontext--managementchanges) | `GET /v1/management/changes` | 単発 | 1000 / - | なし | `mcp` (管理用) |
| [`management.decide`](management.md#managementdecide) | `POST /v1/management/decisions` | 単発 | 1000 / - | あり | `mcp` (管理用) |
| [`management.submit-request`](management.md#managementsubmit-request) | `POST /v1/management/requests` | 単発 | 1000 / - | あり | `mcp` (管理用) |
| [`management.get-request`](management.md#managementget-request) | `GET /v1/management/requests/:key` | 単発 | 1000 / - | なし | `mcp` (管理用) |
| [`management.evaluate`](management.md#managementevaluate) | `POST /v1/management/requests/:key/evaluate` | 単発 | 1000 / - | あり | `mcp` (管理用) |
| [`management.acknowledge`](management.md#managementacknowledge) | `POST /v1/management/acknowledge` | 単発 | 1000 / - | あり | `mcp` (管理用) |
| [`breaker.get`](management.md#breakerget) | `GET /v1/autonomous-loop/circuit-breaker` | 単発 | 1000 / - | あり (冷却の後は閉じる) | 見つからない |
| [`breaker.check`](management.md#breakercheck) | `POST /v1/autonomous-loop/circuit-breaker/check` | 単発 | 1000 / - | あり | Actio |
| [`breaker.failure`](management.md#breakerfailure--breakersuccess) | `POST /v1/autonomous-loop/circuit-breaker/failure` | 単発 | 1000 / - | あり | 見つからない |
| [`breaker.success`](management.md#breakerfailure--breakersuccess) | `POST /v1/autonomous-loop/circuit-breaker/success` | 単発 | 1000 / - | あり | 見つからない |
| [`breaker.trip`](management.md#breakertrip--breakerreset--breakerconfigure) | `POST /v1/autonomous-loop/circuit-breaker/trip` | 単発 | 1000 / - | あり | 見つからない |
| [`breaker.reset`](management.md#breakertrip--breakerreset--breakerconfigure) | `POST /v1/autonomous-loop/circuit-breaker/reset` | 単発 | 1000 / - | あり | 見つからない |
| [`breaker.configure`](management.md#breakertrip--breakerreset--breakerconfigure) | `PATCH /v1/autonomous-loop/circuit-breaker/config` | 単発 | 1000 / - | あり | 見つからない |
| [`bounty.submit`](management.md#bountysubmit) | `POST /v1/bounty/reports` | 単発 | 1000 / - | あり | AI のセッション、Cocoiru |
| [`bounty.amend`](management.md#bountyamend--bountywithdraw) | `POST /v1/bounty/reports/:id/amend` | 単発 | 1000 / - | あり | AI のセッション、Cocoiru |
| [`bounty.withdraw`](management.md#bountyamend--bountywithdraw) | `POST /v1/bounty/reports/:id/withdraw` | 単発 | 1000 / - | あり | AI のセッション、Cocoiru |
| [`bounty.appeal`](management.md#bountyappeal) | `POST /v1/bounty/reports/:id/appeal` | 単発 (外の応答待ち、上限 45 秒) | 1000 / - | あり | AI のセッション、Cocoiru |
| [`bounty.set-public-name`](management.md#bountyset-public-name) | `POST /v1/bounty/reporters/public-name` | 単発 | 1000 / - | あり | Cocoiru |
| [`bounty.public-reports`](management.md#bountypublic-reports--bountypublic-projects) | `GET /v1/bounty/public-reports` | 単発 | 1000 / - | なし | Actio |
| [`bounty.public-projects`](management.md#bountypublic-reports--bountypublic-projects) | `GET /v1/projects/public-issues` | 単発 | 1000 / - | なし | Actio |
| [`bounty.reports`](management.md#bountyreports--bountyreport) | `GET /v1/bounty/reports` | 単発 | 1000 / - | なし | `browser` |
| [`bounty.report`](management.md#bountyreports--bountyreport) | `GET /v1/bounty/reports/:id` | 単発 | 1000 / - | なし | `browser` |
| [`bounty.events`](management.md#bountyevents) | `GET /v1/bounty/events` | 単発 | 1000 / - | なし | `browser` |
| [`bounty.judge`](management.md#bountyjudge--bountydecide-appeal--bountyretry-task) | `POST /v1/admin/bounty/reports/:id/judgement` | チェーン (運び方は未確定) | 1000 / 120000 | あり | `browser` |
| [`bounty.decide-appeal`](management.md#bountyjudge--bountydecide-appeal--bountyretry-task) | `POST /v1/admin/bounty/reports/:id/appeal-decision` | チェーン (運び方は未確定) | 1000 / 120000 | あり | `browser` |
| [`bounty.retry-task`](management.md#bountyjudge--bountydecide-appeal--bountyretry-task) | `POST /v1/admin/bounty/reports/:id/retry-task` | チェーン (運び方は未確定) | 1000 / 120000 | あり | `browser` |
| [`bounty.close`](management.md#bountyclose) | `POST /v1/admin/bounty/reports/:id/close` | 単発 (外の応答待ち、上限 45 秒) | 1000 / - | あり | `browser` |
| [`bounty.cocoiru-key`](management.md#bountycocoiru-key--bountyset-cocoiru-key) | `GET /v1/admin/bounty/cocoiru-key` | 単発 | 1000 / - | なし | `browser` |
| [`bounty.set-cocoiru-key`](management.md#bountycocoiru-key--bountyset-cocoiru-key) | `PUT /v1/admin/bounty/cocoiru-key` | 単発 | 1000 / - | あり | `browser` |
| [`bounty.create-event`](management.md#bountycreate-event--bountyupdate-event--bountyend-event) | `POST /v1/admin/bounty/events` | 単発 | 1000 / - | あり | `browser` |
| [`bounty.update-event`](management.md#bountycreate-event--bountyupdate-event--bountyend-event) | `PATCH /v1/admin/bounty/events/:id` | 単発 | 1000 / - | あり | `browser` |
| [`bounty.end-event`](management.md#bountycreate-event--bountyupdate-event--bountyend-event) | `POST /v1/admin/bounty/events/:id/end` | 単発 | 1000 / - | あり | `browser` |

### 設定と接続の API (47)

定義: [admin-settings.md](admin-settings.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`settings.list`](admin-settings.md#settingslist) | `GET /v1/admin/settings` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`settings.set`](admin-settings.md#settingsset) | `PUT /v1/admin/settings` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`settings.state`](admin-settings.md#settingsstate) | `GET /v1/admin/state` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`settings.value`](admin-settings.md#settingsvalue) | `GET /v1/admin/{chat-mute, rules-enabled, cc-workflow, revisor-auto-submit, delegation-watchdog, workspace-root, workspace-roots, github-org}` | 単発 | 1000 / - | なし | `browser` (`rules-enabled` だけ) |
| [`settings.value-set`](admin-settings.md#settingsvalue) | `PUT` 同じ 8 つと、`/v1/admin/{harness-strong-impl-models, mention-user-id}` | 単発 | 1000 / - | あり | `browser` (`chat-mute`、`rules-enabled`、`workspace-roots`、`github-org`) |
| [`settings.workflows`](admin-settings.md#settingsworkflows) | `GET /v1/admin/workflows` | 単発 | 1000 / - | なし | 見つからない |
| [`settings.workflow-set`](admin-settings.md#settingsworkflows) | `PUT /v1/admin/workflows/:key` | 単発 | 1000 / - | あり | 見つからない |
| [`discord.config`](admin-settings.md#discordconfig-と-slackconfig) | `GET /v1/admin/discord/config` | 単発 | 1000 / - | なし | `browser` |
| [`discord.config-set`](admin-settings.md#discordconfig-と-slackconfig) | `PUT /v1/admin/discord/config` | 単発 | 1000 / - | あり | `browser` |
| [`slack.config`](admin-settings.md#discordconfig-と-slackconfig) | `GET /v1/admin/slack/config` | 単発 | 1000 / - | なし | `browser` |
| [`slack.config-set`](admin-settings.md#discordconfig-と-slackconfig) | `PUT /v1/admin/slack/config` | 単発 | 1000 / - | あり | `browser` |
| [`discord.start`、`.stop`、`.restart`](admin-settings.md#discordstart-と-slackstart) | `POST /v1/admin/discord/{start, stop, restart}` | 単発 | 1000 / - | あり | `browser` |
| [`slack.start`、`.stop`、`.restart`](admin-settings.md#discordstart-と-slackstart) | `POST /v1/admin/slack/{start, stop, restart}` | 単発 | 1000 / - | あり | `browser` |
| [`slack.member-map`、`slack.member-map-set`](admin-settings.md#slackmember-map-と-slackalways-invite) | `GET, PUT /v1/admin/slack/member-map` | 単発 | 1000 / - | なし / あり | `browser` |
| [`slack.always-invite`、`slack.always-invite-set`](admin-settings.md#slackmember-map-と-slackalways-invite) | `GET, PUT /v1/admin/slack/always-invite` | 単発 | 1000 / - | なし / あり | 見つからない |
| [`github.status`](admin-settings.md#githubstatus) | `GET /v1/admin/github` | 単発 | 1000 / - | なし | `browser` |
| [`github.webhook-secret-set`](admin-settings.md#githubwebhook-secret-set) | `PUT /v1/admin/github/webhook-secret` | 単発 | 1000 / - | あり | `browser` |
| [`github.webhook-secret-clear`](admin-settings.md#githubwebhook-secret-set) | `DELETE /v1/admin/github/webhook-secret` | 単発 | 1000 / - | あり | `browser` |
| [`revisor.config-set`](admin-settings.md#revisorconfig-set) | `PUT /v1/admin/revisor/config` | 単発 | 1000 / - | あり | `browser` |
| [`line.channels`](admin-settings.md#linechannels) | `GET /v1/admin/line-webhook/channels` | 単発 | 1000 / - | なし | `browser` |
| [`line.channel-secret-set`、`-clear`](admin-settings.md#linechannels) | `PUT, DELETE /v1/admin/line-webhook/channels/:channel/secrets/:field` | 単発 | 1000 / - | あり | `browser` |
| [`line.services`](admin-settings.md#lineservices) | `GET /v1/admin/line-webhook/services` | 単発 | 1000 / - | なし | `browser` |
| [`line.relay-token-set`、`-clear`](admin-settings.md#lineservices) | `PUT, DELETE /v1/admin/line-webhook/services/:service/relay-token` | 単発 | 1000 / - | あり | `browser` |
| [`line.push-token-issue`、`-clear`](admin-settings.md#lineservices) | `POST, DELETE /v1/admin/line-webhook/services/:service/push-token` | 単発 | 1000 / - | あり | `browser` |
| [`line.push-enabled-set`](admin-settings.md#lineservices) | `PUT /v1/admin/line-webhook/services/:service/push-enabled` | 単発 | 1000 / - | あり | `browser` |
| [`line.keywords-set`](admin-settings.md#lineservices) | `PUT /v1/admin/line-webhook/services/:service/keywords` | 単発 | 1000 / - | あり | `browser` |
| [`line.links`](admin-settings.md#linelinks) | `GET /v1/admin/line-webhook/links` | 単発 | 1000 / - | なし | `browser` |
| [`line.link-default`](admin-settings.md#linelinks) | `PUT /v1/admin/line-webhook/links/:id/default` | 単発 | 1000 / - | あり | `browser` |
| [`line.link-remove`](admin-settings.md#linelinks) | `DELETE /v1/admin/line-webhook/links/:id` | 単発 | 1000 / - | あり | `browser` |
| [`line.webhook`](admin-settings.md#linewebhook) | `POST /hooks/line/:channel` | 単発 (外の応答待ち、上限 5 秒) | 1000 / - | あり | LINE |
| [`line.push`](admin-settings.md#linepush) | `POST /hooks/line/:channel/push/:service` | 単発 (外の応答待ち、上限 5 秒 × 組の数) | 1000 / - | あり | 登録したサービス (呼ぶコードは見つからない) |
| [`chat-relay.targets`](admin-settings.md#chat-relaytargets) | `GET /v1/admin/discord-chat-relay/targets` | 単発 | 1000 / - | なし | `browser` |
| [`chat-relay.token-set`、`-clear`](admin-settings.md#chat-relaytargets) | `PUT, DELETE /v1/admin/discord-chat-relay/targets/:target/secrets/:field` | 単発 | 1000 / - | あり | `browser` |
| [`budget.org`](admin-settings.md#budgetorg) | `GET /v1/admin/budgets/org` | 単発 | 1000 / - | なし | `browser`、`cli` |
| [`budget.org-get`](admin-settings.md#budgetorg) | `GET /v1/admin/budgets/org/:vendor` | 単発 | 1000 / - | なし | 見つからない |
| [`budget.org-set`](admin-settings.md#budgetorg) | `PUT /v1/admin/budgets/org/:vendor` | 単発 | 1000 / - | あり | `browser` |
| [`budget.self`](admin-settings.md#budgetself) | `GET /v1/admin/budgets/self` | 単発 | 1000 / - | なし | `browser`、`cli` |
| [`budget.self-set`](admin-settings.md#budgetself) | `PUT /v1/admin/budgets/self` | 単発 | 1000 / - | あり | `browser` |
| [`budget.stop-get`](admin-settings.md#budgetstop) | `GET /v1/admin/budgets/stop` | 単発 | 1000 / - | なし | `browser` |
| [`budget.stop`](admin-settings.md#budgetstop) | `PUT /v1/admin/budgets/stop` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`budget.ledger`、`budget.refusals`、`budget.log`](admin-settings.md#budgetledger) | `GET /v1/admin/budgets/{ledger, refusals, log}` | 単発 | 1000 / - | なし | `browser` |
| [`budget.companies`、`budget.people`、`budget.hmac-keys`](admin-settings.md#budgetcompanies) | `GET /v1/admin/budgets/{companies, people, hmac-keys}` | 単発 | 1000 / - | なし | `browser` |
| [`clients.list`](admin-settings.md#clientslist) | `GET /v1/admin/interface-clients` | 単発 | 1000 / - | なし | `browser`、`cli` |
| [`clients.create`](admin-settings.md#clientscreate) | `POST /v1/admin/interface-clients` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`clients.revoke`](admin-settings.md#clientsrevoke) | `POST /v1/admin/interface-clients/:id/revoke` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`clients.calls`](admin-settings.md#clientscalls) | `GET /v1/admin/interface-clients/calls` | 単発 | 1000 / - | なし | `cli` |
| [`interfaces.self`](admin-settings.md#interfacesself) | `GET /v1/interfaces/self` | 単発 | 1000 / - | なし | `concordia-mcp` (起動のとき) |

### 画面とチャットの API (20)

定義: [screens.md](screens.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`screen.file`](screens.md#screenfile) | `GET, HEAD` ほかの口が取らない道 | 単発 | 1000 / - | なし | `browser` |
| [`push.key`](screens.md#pushkey) | `GET /v1/push/vapid-public-key` | 単発 | 1000 / - | なし | `browser` |
| [`push.subscribe`](screens.md#pushsubscribe) | `POST /v1/push/subscriptions` | 単発 | 1000 / - | あり | `browser` |
| [`push.unsubscribe`](screens.md#pushunsubscribe) | `DELETE /v1/push/subscriptions` | 単発 | 1000 / - | あり | 見つからない |
| [`assistant.overview`](screens.md#assistantoverview) | `GET /v1/chat/assistant` | 単発 | 1000 / - | なし | `browser` |
| [`assistant.thread-create`](screens.md#assistantthread-create) | `POST /v1/chat/assistant/threads` | 単発 | 1000 / - | あり | `browser` |
| [`assistant.thread`](screens.md#assistantthread) | `GET /v1/chat/assistant/threads/:id` | 単発 | 1000 / - | なし | `browser` |
| [`assistant.send`](screens.md#assistantsend) | `POST /v1/chat/assistant/threads/:id/messages` | チェーン (運び方は未確定) | 1000 / 210000 | あり | `browser` |
| [`assistant.thread-remove`](screens.md#assistantthread-remove) | `DELETE /v1/chat/assistant/threads/:id` | 単発 | 1000 / - | あり | `browser` |
| [`actio-chat.request`](screens.md#actio-chatrequest) | `POST /v1/actio-chat/request` | 単発 (外の応答待ち、上限 25 秒) | 1000 / - | あり | `actio` |
| [`actio-chat.review`](screens.md#actio-chatreview) | `POST /v1/actio-chat/review` | 単発 | 1000 / - | なし | `actio` |
| [`services.discord`](screens.md#servicesdiscord) | `GET /v1/discord/relay-health` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`inbox.list`](screens.md#inboxlist) | `GET /v1/inbox` | 単発 | 1000 / - | なし | `browser` |
| [`inbox.read`、`inbox.snooze`](screens.md#inboxlist) | `POST /v1/inbox/:key/{read, snooze}` | 単発 | 1000 / - | なし | `browser` |
| [`empty.sessions`](screens.md#中身を持たない口) | `GET /v1/sessions`、`GET /v1/sessions/:id[/…]` | 単発 | 1000 / - | なし | `browser`、`lictor`、`memoria`、TS 版の hook |
| [`empty.session-logs`](screens.md#中身を持たない口) | `GET /v1/session-logs`、`GET /v1/session-logs/:id` | 単発 | 1000 / - | なし | `browser` |
| [`empty.stats`](screens.md#中身を持たない口) | `GET /v1/stat`、`GET /v1/stat/:id` | 単発 | 1000 / - | なし | `browser` |
| [`empty.io`](screens.md#中身を持たない口) | `/v1/io` の下の全部 (method を問わない) | 単発 | 1000 / - | なし | `browser` (声の画面) |
| [`concordia-cli`](screens.md#concordia-cli) | 実行ファイル | - | - | 操作による | `cli` |
| [`concordia-mcp`](screens.md#concordia-mcp) | 実行ファイル (標準入出力の JSON-RPC) | - | - | 操作による | `mcp` |

### 運営エンジン (ANA) の API (17)

定義: [ana.md](ana.md)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`ana.page`](ana.md#anapage) | `GET /ana` | 単発 | 1000 / - | なし | `browser` |
| [`ana.runs`](ana.md#anaruns) | `GET /v1/ana/runs` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`ana.run`](ana.md#anarun) | `GET /v1/ana/runs/:id` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`ana.decisions`](ana.md#anadecisions) | `GET /v1/ana/decisions` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`ana.services`](ana.md#anaservices) | `GET /v1/ana/services` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`ana.flows`](ana.md#anaflows) | `GET /v1/ana/flows` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`ana.metrics`](ana.md#anametrics) | `GET /v1/ana/metrics` | 単発 | 1000 / - | なし | `browser`、`cli`、`mcp` |
| [`ana.start`](ana.md#anastart) | `POST /v1/ana/runs` | チェーン (運び方は未確定) | 1000 / フローの期限 | あり | `browser`、`cli` |
| [`ana.cancel`](ana.md#anacancel-と-ほかの操作) | `POST /v1/ana/runs/:id/cancel` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.pause`](ana.md#anacancel-と-ほかの操作) | `POST /v1/ana/runs/:id/pause` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.resume`](ana.md#anacancel-と-ほかの操作) | `POST /v1/ana/runs/:id/resume` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.recheck`](ana.md#anacancel-と-ほかの操作) | `POST /v1/ana/runs/:id/recheck` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.reauthenticate`](ana.md#anacancel-と-ほかの操作) | `POST /v1/ana/runs/:id/reauthenticate` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.answer`](ana.md#anaanswer) | `POST /v1/ana/decisions/:id` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.transfer-receipt`](ana.md#anatransfer-receipt) | `POST /v1/ana/works/:id/transfer-receipt` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.rebase`](ana.md#anarebase) | `POST /v1/ana/works/:id/rebase` | 単発 | 1000 / - | あり | `browser`、`cli` |
| [`ana.report-event`](ana.md#anareport-event) | サービス間通信 `ReportEvent` | 単発 | 1000 / - | あり | 運営に加わるサービス |

## 写していない口

TS 版にあって C++ 版に無い口は、下の道の下なら 404 `not_ported` と `detail` (理由) を返す。ほかの道は 404 `not_found`。
同じ道の下でも、上の一覧にある口は答える。

| 道 | 理由 |
|---|---|
| `/v1/sessions`、`/v1/session-logs`、`/v1/stat`、`/v1/delegation`、`/v1/chores`、`/v1/admin/{spawn-session, stop-session, lictor, ws-cleanup}`、`/v1/instructions/history` への書き込み | セッションを起動も管理もしない。委託は連合の台帳を通す |
| `/v1/subsidiaries`、`/v1/teams`、`/v1/departments`、`/v1/requester-profiles` の一部 | 組織の機能のうち、まだ写していない分 |
| `/v1/rules`、`/v1/harness-rules`、`/v1/skills` の一部 | 巡回のルールの実行と、LLM での下書きは持たない。辞書としてだけ持つ |
| `/v1/library`、`/v1/developer-tools` | 個人の PC の物は読まず、動かさない。各自の Nexus が扱う |
| `/v1/cost`、`/v1/harness`、`/v1/work` の一部 | Nexus の報告を見せるだけで、自分では集めない |
| `/v1/cost-feed`、`/v1/admin/cost-budget`、`/v1/model-catalog`、`/v1/reports` | やめた機能 |
| `/v1/admin/web-hosts` | 開発用のサーバーの設定で、使わない |

Discord と Slack のコマンドは API ではないので、ここには載せない。同じ処理を通るものは、各節の「使う相手」に書いた。
