---
type: interface
title: "PR と Issue の API"
service: concordia
domain: http-interface
status: implemented
related:
  - ../feature/pr-queue.md
  - ../feature/revisor-local-pr-submission.md
  - ../feature/local-pr-merge-authorization.md
  - ../feature/github-issue-workflow.md
updated: 2026-12-25
---

# PR と Issue の API

一覧と共通の決まりは [README.md](README.md)。Concordia が覚えている GitHub の PR、Revisor の local PR、GitHub の Issue から始めた作業を扱う。

## 共通

- local PR の正本は Revisor。Concordia は写しを持たず、要求のたびに聞く。
- Revisor が失敗したときの生の文は、応答にも記録にも出さない。決まった理由の名前に分ける。
- 本文は 256 KiB まで。超えるか JSON でなければ、空の本文として扱う。

## prs.queue

| 項目 | 内容 |
|---|---|
| 目的 | 今どの PR を見ればよいかを、並べて返す |
| 口 | `GET /v1/prs?repo=&author=`、文だけなら `GET /v1/prs/digest` |
| 認証と認可 | **入口** |

`repo` は `repo_origin`、`author` は作った側のセッション ID。どちらも任意で、前後の空白を落として完全一致で絞る。

応答は `generated_at` (秒)、`counts`、`grouped` (`ready`、`needs_review`、`in_progress`、`merged_recent`)、`queue`。PR の項目は [`prs.records`](#prsrecords)。
`digest` は絞り込みを受けず、`{"markdown": 文字列}` を返す。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `pr_records_unavailable` | 503 | DB が無い | |
| `pr_records_unreadable` | 500 | 読めない | 時間を置く |

読取だけで、状態は変わらない。

| 入力・状況 | 期待結果 |
|---|---|
| 審査待ちと下書きがある | `needs_review` と `in_progress` に分かれる。テスト済み: `pr_test.cpp` |
| 知らない `repo` | 200、空の並び |

## prs.records

`GET /v1/prs/list?state=&repo=&author=&limit=`。**入口**。覚えている PR を `items` の配列で返す。

- `state` は `draft`、`open`、`merged`、`closed` をカンマで並べる。知らない語は無視し、全部が知らない語なら絞らない。
- `limit` は 1 以上の数。小数は切り下げ、数でなければ既定の件数になる。

| 項目 | 型 | 内容 |
|---|---|---|
| `id` | 文字列 | |
| `repo_origin`、`title`、`url`、`head_branch`、`base_branch` | 文字列か null | |
| `repo_path`、`note`、`head_sha` | 文字列か null | |
| `number`、`additions`、`deletions`、`changed_files` | 整数か null | |
| `state` | 文字列 | `draft`、`open`、`merged`、`closed` |
| `ci_status`、`review_state` | 文字列か null | |
| `author_session_id`、`persona_id`、`persona_name` | 文字列か null | |
| `created_at`、`updated_at`、`merged_at`、`closed_at` | 整数か null | 秒 |

error は [`prs.queue`](#prsqueue) と同じ。

| 入力・状況 | 期待結果 |
|---|---|
| `state=open,xyz` | `open` だけ。テスト済み: `pr_test.cpp` |
| `limit=abc` | 200。既定の件数 |

## prs.local

`GET /v1/prs/revisor`。**入口**。Revisor の local PR を返す。Revisor を 10 秒まで待つ。

| 項目 | 型 | 内容 |
|---|---|---|
| `configured` | 真偽 | Revisor が設定されているか |
| `base_url` | 文字列か null | |
| `pull_requests` | 配列 | 下の表 |
| `error`、`error_reason` | 文字列か null | 読めなかったとき。`error_reason` は決まった語 |

| `pull_requests` の項目 | 型 |
|---|---|
| `id`、`repository`、`title`、`author`、`status`、`checkStatus`、`headRef`、`baseRef`、`createdAt`、`updatedAt` | 文字列 |
| `number` | 整数 |
| `draft` | 真偽 |
| `headSha`、`reviewedHeadSha`、`reviewer`、`humanQuestion`、`sessionId`、`reviewLane` | 文字列か null |
| `mergeCommitSha` | 文字列。無ければ項目が無い |
| `labels`、`reasons`、`advisories` | 配列 |

**Revisor が落ちていても 200 で答える。** 画面を開けるようにするためで、呼び手は `error` を見る。チェーンにするときは `error` に変える。

| 入力・状況 | 期待結果 |
|---|---|
| Revisor が未設定 | 200、`configured: false`、空の配列。テスト済み: `pr_test.cpp` |
| 10 秒答えない | 200、`error_reason: "timeout"`。テスト済み: 同じ |

## prs.local-digest

`GET /v1/prs/revisor/digest?repository=owner/repo`。**入口**。開いている local PR を文にして返す。応答は `markdown`、`open_count`、`error` (無ければ null)。Revisor が読めなくても 200。

`repository` が `owner/repo` の形でなければ 400 `repository_invalid`。手元のパスは受けない。

| 入力・状況 | 期待結果 |
|---|---|
| 1 つのリポに絞る | その分だけ。テスト済み: `pr_test.cpp` |
| `repository=/home/x` | 400 |

## prs.submit

| 項目 | 内容 |
|---|---|
| 目的 | 手元の枝を、Revisor の審査へ出す |
| 口 | `POST /v1/prs/local/direct` |
| 版 | 1 |
| 認証と認可 | **入口**。`repo_path` が、決めた作業場所の中にあること |
| 副作用 | Revisor に local PR を作る、または出し直す |
| `timeoutMs` | 60000。git (1 回 5 秒)、Revisor の登録の確認 15 秒と提出 15 秒 |
| `retainMs` / `durable` / `cancel` | 3600000 / `true` / `none` |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repo_path` | 文字列 | 必須 | 空でない。作業場所の中 |
| `branch` | 文字列 | 任意 | 省くと今の枝 |
| `session_id` | 文字列 | 任意 | 作った側の名前 |
| `pr_content` | 文字列 | 任意 | 空白だけなら、省いたのと同じ |
| `fast_lane` | 真偽 | 任意 | `true` は 503 `local_pr_fast_lane_unavailable` (`session_id` が無ければ 400) |

```text
pr-submit
├─ inspect                       枝、コミット、登録を確かめる
├─ find-open     after inspect   同じ枝の開いた local PR を探す
└─ submit        after find-open Revisor へ出す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `inspect` | - | 必須 | `repository, branch, headSha` | `no-branch`、`on-base-branch`、`no-commits`、`repository-not-registered` (どれも不可) | git、`revisor` | 上限 25 秒 |
| `find-open` | `inspect` | 必須 | `existing?:Id` | `revisor-unavailable` (可) | `revisor` | 上限 10 秒 |
| `submit` | `find-open` | 必須 | `pullRequest, resubmitted:真偽` | `rejected` (不可)、`revisor-unavailable` (可) | `revisor` | 上限 15 秒 |

深さは 2、単位の数は最大 4。`submit` の答えが届かなければ、もう一度出さずに `find-open` と同じ読み方で確かめ、それでも分からなければ `effect` は `unknown`。

今の応答は、出せても出せなくても 200。

| 形 | 意味 |
|---|---|
| `{submitted: true, pullRequest}` | 出した |
| `{submitted: false, resubmitted: true, pullRequest}` | 開いていた PR を出し直した |
| `{submitted: false, reason, detail?}` | 出していない。`reason` は `no_branch`、`on_base_branch`、`repository_not_registered`、`no_commits`、`already_open`、`error` |

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| (文) | 400 | `repo_path` が無い、`pr_content` や `fast_lane` の型違い。`error` に文が入る | 直す |
| `local_pr_submission_unavailable` | 503 | Revisor が未設定 | |
| `internal_error` | 500 | 自分の失敗。結果は不明 | `prs.local` で確かめる |

| 入力・状況 | 期待結果 |
|---|---|
| 新しい枝 | `submitted: true`。テスト済み: `revisor_write_test.cpp` |
| base の枝の上 | `submitted: false`、`on_base_branch`。チェーンでは `inspect` が `failed` |
| 提出の応答が切れた | 実際の状態を読み直して答える。テスト済み: 同じ |
| 1 秒を超える | `pending`、残りは push |

切り替え: 今の口は、できなかったときも 200 を返す。`concordia-cli` と `concordia-mcp` が新しい口へ移り、呼び出しが 14 日間無ければ消す。

## いつも断る口

| 口 | 応答 | 理由 |
|---|---|---|
| `POST /v1/prs/local` | 503 `local_pr_submission_unavailable` | セッションから出す口。C++ 版はセッションを持たない |
| `POST /v1/prs/local/:id/fast-lane` | 503 `local_pr_fast_lane_unavailable` | 同じ |

中身を読まずに断る。TS 版を消すときに一緒に消す。受け入れケース: どんな本文でも 503。

## prs.merge

| 項目 | 内容 |
|---|---|
| 目的 | 人が、審査を通った local PR をマージする |
| 口 | `POST /v1/prs/local/:id/merge` |
| 版 | 1 |
| 認証と認可 | 管理トークン、または持ち主の SSO (組織モードでは owner / admin) で同じオリジンの画面から |
| 副作用 | Revisor がマージする。取り消せない |
| 対象 | Concordia に登録のあるプロジェクトの PR だけ |
| `timeoutMs` | 240000 (4 分)。Revisor を 180 秒、前後の読み取りを各 30 秒 |
| `retainMs` / `durable` / `cancel` | 3600000 / `true` / `none` |

`:id` は local PR の ID。本文は任意で、`session_id` (文字列) だけを読む。記録にだけ使う。

```text
pr-merge
├─ check                     対象のプロジェクトと、今の状態を確かめる
├─ merge     after check     Revisor に頼む
└─ confirm   after merge     結果が不明なときだけ足す。実際の状態を読む
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `check` | - | 必須 | `repository, alreadyMerged:真偽` | `scope-denied` (不可) | `revisor` | 上限 30 秒 |
| `merge` | `check` | 任意 | `mergeCommitSha?` | `not-open`、`conflict`、`gate-not-passed`、`unauthorized`、`not-found`、`security-blocked` (不可)、`review-outdated`、`in-progress`、`publish-failed`、`unreachable`、`timeout` (可) | `revisor` | 上限 180 秒 |
| `confirm` | `merge` | 必須 | `merged:真偽` | `unknown` | `revisor` | 上限 30 秒 |

- `merge` は任意の単位にする。必須にすると、その失敗で `confirm` が始まらない。`confirm` が要らないとき、根は `merge` の結果で決まる。
- `alreadyMerged` なら `merge` を作らずに `succeeded`。
- Revisor がチェーンを話すようになれば、`merge` は呼び出しの単位になり、`confirm` は `ReadChain` に代わる。
- 深さは 2、単位の数は最大 4。

### 応答とエラー

今の応答は 200 `{"merged": true, "local_pr_id": …}`。前から済んでいれば `already_merged: true`、時間切れの後に済んでいると分かれば `timed_out: true` が付く。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `merge_authorizer_unknown` | 403 | 管理トークンも SSO も無い | トークンを付ける |
| `merge_not_authorized` | 403 | 持ち主でない、別のオリジン | |
| `merge_project_scope_denied` | 403 | 登録の無いプロジェクト。`reason` と `detail` が付く | プロジェクトを登録する |
| `local_pr_merge_failed` | 502 | `reason` は `not_open`、`conflict`、`gate_not_passed`、`unauthorized`、`unreachable`、`timeout`、`unknown`、`not_found`、`review_outdated`、`in_progress`、`security_blocked`、`publish_failed` | `timeout`、`unknown`、`publish_failed` は `prs.local` で確かめる。`review_outdated` と `in_progress` は、審査かマージが終わってから送り直す |
| `local_pr_merge_unavailable` | 503 | Revisor が未設定 | |
| `handler_timeout` | 503 | 30 秒を過ぎた。**マージは続く** | `prs.local` で確かめる |

`reason` は、Revisor の応答の `code` (`REVISOR_…`、4xx のとき) を先に見て決める。`code` が無ければ、409 の文から読む。
後ろの 5 つの `reason` は、Revisor が `code` を付けたときだけ出る。

送り直してよい。済んでいれば `already_merged` になる。

| 入力・状況 | 期待結果 |
|---|---|
| 審査を通った PR | 200。テスト済み: `revisor_write_test.cpp` |
| トークンの無い loopback | 403。Revisor を呼ばない。テスト済み: 同じ |
| 60 秒かかる | 今は 30 秒で 503。チェーンでは 1 秒で `pending`、終わりは push |
| Revisor が 400 と `REVISOR_STALE_REVIEW` を返す | 502、`review_outdated`。文が変わっても同じ。テスト済み: 同じ |
| 応答が切れたが、マージは済んでいる | 200、`timed_out: true`。テスト済み: 同じ |

切り替え: 画面と CLI は 503 を「断られた」と出すことがある。新しい口は `pending` を返す。画面と CLI が移り、呼び出しが 14 日間無ければ今の口を消す。

## prs.close

`POST /v1/prs/local/:id/close`。local PR を、マージせずに閉じる。認証は [`prs.merge`](#prsmerge) と同じ (code は `close_authorizer_unknown`、`close_not_authorized`)。

本文は `session_id` と `reason`。`reason` は前後の空白を落とし、500 文字で切る。
`reason` は必須。Revisor が理由の無い close を断るので、Concordia は送る前に断る。

応答は 200 `{"closed": true, "local_pr_id": …}`。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `close_reason_required` | 400 | `reason` が無い、空白だけ、文字列でない | 理由を付ける |
| `local_pr_close_failed` | 502 | Revisor の失敗。Revisor が `code` を付けたときだけ、`reason` (値は [`prs.merge`](#prsmerge) と同じ) が付く | 前の要求が通っていれば `prs.local` で分かる |
| `local_pr_close_unavailable` | 503 | Revisor が未設定 | |

| 入力・状況 | 期待結果 |
|---|---|
| 600 文字の理由 | 500 文字で切って通す。テスト済み: `revisor_write_test.cpp` |
| 理由なし | 400。Revisor を呼ばない。テスト済み: 同じ |

## prs.revisor-config

`GET /v1/admin/revisor/config`。**入口**。Revisor へ付ける鍵があるかだけを返し、値は返さない。書く口は [admin-settings.md](admin-settings.md) にある。

応答は `workflow_token_set` (真偽) と `source` (`db`、`none`)。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `revisor_config_unavailable` | 503 | DB が無い | |
| `secret_key_unavailable` | 503 | 暗号化した値はあるが、開く鍵が無い | 鍵を置く |
| `revisor_config_unreadable` | 500 | 値が壊れている | 入れ直す |

| 入力・状況 | 期待結果 |
|---|---|
| 入っている | `workflow_token_set: true`。テスト済み: `pr_test.cpp` |
| 開く鍵が違う | `none` と答えずに error。テスト済み: 同じ |

## issues.webhook

| 項目 | 内容 |
|---|---|
| 目的 | GitHub から、Issue にラベルが付いたことを受け取り、作業を始める |
| 口 | `POST /v1/github/webhook` |
| 認証と認可 | 見出し `x-hub-signature-256` の署名。リポジトリごとの鍵、無ければ共通の鍵 |
| 副作用 | 信頼する人のラベルなら、連合の台帳へタスクを積む。ほかの人なら承認待ちにする |
| 旗 | `CONCORDIA_GITHUB_ISSUE_RUNS=1` と、設定の `admin.workflow.github.enabled` |
| 本文の上限 | 1 MiB |

公開ホストでも、この道の `POST` だけは SSO を求めず、署名で確かめる。届かなかった分は、巡回が拾い直す。

| 応答 | status | 条件 |
|---|---|---|
| `{ok: true, outcome}` | 202 | 作業の対象になった。断ったときも 202 で、`outcome` に理由の名前 |
| `{ok: true, ignored}` | 200 | 対象でない知らせ |
| `{ok: true, duplicate: true}` | 200 | 同じ `x-github-delivery` |
| `{ok: true, pong: true}` | 200 | `ping` |

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `payload_too_large` | 413 | 1 MiB 超 | |
| `invalid_signature` | 401 | 署名が合わない | 鍵を入れ直す |
| `webhook_secret_unset`、`webhook_secret_unavailable` | 503 | 鍵が無い、読めない | 鍵を入れる |
| `github_issue_runs_disabled` / `workflow_disabled` | 503 / 409 | 旗が切 / 設定が切。署名を通った相手にだけ見せる | |
| `missing_delivery_id`、`invalid_json` | 400 | 見出しか本文が無い | |

| 入力・状況 | 期待結果 |
|---|---|
| 信頼する人がラベルを付ける | 202、`dispatched`。テスト済み: `github_issues_test.cpp` |
| 同じ知らせを 2 回 | 2 回目は `duplicate`。テスト済み: 同じ |

## issues.list

`GET /v1/github/issue-runs?status=&limit=`。**閲覧**。旗が切でも読める。応答は `runs` の配列。

`status` はカンマ区切りで 200 文字まで、`limit` は 1〜500 (既定 100)。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`repo_origin`、`issue_title`、`issue_url`、`label`、`actor`、`issue_author`、`repo_path`、`branch` | 文字列 | |
| `issue_number`、`created_at`、`updated_at` | 整数 | |
| `status` | 文字列 | 下の状態 |
| `project_code`、`delegation_run_id`、`local_pr_id`、`github_pr_url`、`detail`、`issue_body_sha256` | 文字列か null | |

| 状態 | 次 |
|---|---|
| `queued`、`ready`、`dispatching` | 台帳へ積む途中 |
| `dispatch_unknown` | 積めたか分からない。巡回が確かめる |
| `awaiting_approval` | 人の承認待ち |
| `running`、`pr_submitted`、`review_passed` | 作業中、審査中、公開の途中 |
| `published`、`skipped`、`failed` | 終わり |

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_query`、`invalid_status` | 400 | 値域の外、知らない状態 | 直す |
| `github_issue_runs_unavailable` | 503 | 組み込んでいない | |

| 入力・状況 | 期待結果 |
|---|---|
| 旗が切 | 200。テスト済み: `github_issues_test.cpp` |
| `status=xyz` | 400 |

## issues.approve

| 項目 | 内容 |
|---|---|
| 目的 | 信頼する人以外が付けたラベルの作業を、人が始めてよいと決める |
| 口 | `POST /v1/github/issue-runs/:id/approve`。本文は無い |
| 認証と認可 | **管理**。旗は [`issues.webhook`](#issueswebhook) と同じ |
| 副作用 | 連合の台帳へタスクを積む。Issue へ文を書く |
| `timeoutMs` | 300000。`gh` を数回 (1 回 60 秒) |
| `retainMs` / `durable` / `cancel` | 3600000 / `true` / `none` |

木は `issue-approve` の下に、`check` (承認待ちか、対象のままか) → `enqueue` (Issue を読み直して台帳へ積む) → `comment` (Issue へ書く。任意)。
深さは 2、単位の数は最大 4。積んだ後のタスクは別の作業で、[federation-socket.md](federation-socket.md) と画面の一覧で追う。

今の応答は 200 で `ok` (積めたか)、`outcome` (名前)、`run` (今の行か null)。**`ok: false` でも 200。**

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `not_found` | 404 | 無い ID | |
| `run_not_awaiting_approval` | 409 | 承認待ちでない。`status` が付く | 一覧を読み直す |
| `project_opted_out` | 409 | 待つ間に対象から外れた | 対象に戻す |

| 入力・状況 | 期待結果 |
|---|---|
| 承認待ち | `dispatched`。行は `running`。テスト済み: `github_issues_test.cpp` |
| 2 人が同時に承認 | 一方だけが通り、もう一方は 409 |
| `gh` が遅い | `pending`、残りは push |

切り替え: `outcome` が `dispatched` でなければ `failed` にする。画面と CLI が移り、14 日間呼び出しが無ければ今の口を消す。

## issues.reject

`POST /v1/github/issue-runs/:id/reject`。承認待ちを、理由を付けて閉じる。認証と旗は [`issues.approve`](#issuesapprove) と同じ。

本文は `reason` (1〜2000 文字、必須) だけで、64 KiB まで。理由は、鍵や手元のパスを伏せてから Issue へ書く。
応答は 200 `{"ok": true, "run": …}`。承認待ちでなければ 409 `run_not_awaiting_approval`。

| 入力・状況 | 期待結果 |
|---|---|
| 理由つき | `skipped`。Issue に文が載る。テスト済み: `github_issues_test.cpp` |
| 理由なし | 400 `invalid_body` |

## issues.retry

| 項目 | 内容 |
|---|---|
| 目的 | 終わった作業を、始める条件から確かめ直してやり直す |
| 口 | `POST /v1/github/issue-runs/:id/retry`。本文は無い。認証と旗は [`issues.approve`](#issuesapprove) と同じ |
| 副作用 | 台帳から行を消し、対象のリポジトリを**全部**巡回する。ほかの Issue の作業も始まりうる |
| `timeoutMs` | 900000。リポジトリごとに `gh` を数回 (1 回 60 秒) |
| `retainMs` / `durable` / `cancel` | 3600000 / `true` / `none` |

木は `issue-retry` の下に、`remove` (行を消す) → `poll` × リポジトリの数 (上限 32、並列。任意) → `settle` (この Issue の新しい行を探す)。
深さは 2、単位の数は最大 35。32 を超えるリポジトリは、一つの単位にまとめて件数を返す。

今の応答は 200 で `ok: true`、`requeued` (新しい行か null)、`poll` (`scanned`、`dispatched`)。終わっていなければ 409 `run_in_progress`、無ければ 404。

今の口は行を先に消すので、`gh` が失敗すると行が残らない。刷新では、確かめてから置き換える。

| 入力・状況 | 期待結果 |
|---|---|
| 失敗した作業 | 新しい行ができる。テスト済み: `github_issues_test.cpp` |
| ラベルが外れている | `requeued: null` |
| 巡回が 30 秒を超える | 今は 503。チェーンでは `pending` |

切り替え: 画面と CLI が新しい口へ移り、14 日間呼び出しが無ければ今の口を消す。

## prs.forum-purge

`POST /v1/discord/test-forum/purge-closed`。**閲覧**。審査の掲示のうち、閉じた投稿を Discord から消す。取り消せない。

本文は `subsidiary_id` (1〜100 文字の文字列か null) だけで、必ず入れる。16 KiB まで。
**null (本社) だけが動く。** 子会社の ID は受け付けるが、何も消さない。

今の応答は 202 `{"accepted": true, "subsidiary_id": …}` で、消した数は返らない。

チェーンでは、根の下に `list` (閉じた投稿を探す) → `delete` (順に消し、`deleted` と `failed` の数を返す)。深さは 2、単位の数は 3。
`timeoutMs` は 600000、`retainMs` は 3600000、`durable` は `true`、`cancel` は `cooperative`。残っていれば、もう一度送れば続きを消す。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | 形が違う | 直す |
| `test_forum_disabled` | 503 | 旗が切 | |

| 入力・状況 | 期待結果 |
|---|---|
| 本社の閉じた投稿 | 消える。記録の行は残る。テスト済み: `test_forum_test.cpp` |
| 公開側の、管理者でない人 | 403 `loopback_only`。テスト済み: 同じ |

切り替え: `concordia-cli` が新しい口へ移り、14 日間呼び出しが無ければ今の口を消す。
