---
type: interface
title: "依頼と管制カードの API"
service: concordia
domain: http-interface
status: implemented
updated: 2026-12-25
---

# 依頼と管制カードの API

一覧と共通の決まりは [README.md](README.md)。連合の WebSocket のフレームはここに書かない。

## 共通

旗と部品。切のときは、書く口だけを断り、読む口は答える。

| 名前の頭 | 旗 (既定は切) | 切のとき | DB が無いとき |
|---|---|---|---|
| `desk` | `CONCORDIA_DESK=1` | 503 `desk_disabled`。受付済みの再送だけは答える | 口ごと 404 |
| `work`、`proposals`、`owner-tickets`、`owner-device-keys`、`owner-entry`、`remote-owner-entry` | `CONCORDIA_LAUNCH_PROPOSALS=1` | 503 `launch_proposals_disabled` | 503 (各節) |
| `instructions` | `CONCORDIA_CRON_AGENTS=1` | 404。`instructions.history` だけは空の 200 | 同じ |
| `tasks`、`federation-sites` | `CONCORDIA_FEDERATION_LISTEN=1` | 503。読む口も答えない | 起動しない |

- 確かめ方を足す 3 つ。
  - **直の loopback**: 接続元が loopback、`Host` が `localhost`・`127.0.0.1`・`[::1]`、公開側でない、転送の印 (`cf-*`、`forwarded`、`x-forwarded-*`、`x-real-ip`) が無い。合わなければ 403 `loopback_required`。
  - **本人の道具の鍵**: 直の loopback に加えて、`x-concordia-widget-caller` か `x-concordia-remote-caller`。Cc 側の値が 32 文字未満なら、無いのと同じ。
  - **指令の鍵**: `x-excubitor-token` か `Authorization` の値。公開側と、loopback でない相手に要る。
- 大きさの上限を超えると、413 でなく 400 (「オブジェクトでない」) になる口がある。`desk.*` と `cards.triage` は 512 KiB、`work.propose` と `federation-sites.create` は 64 KiB。413 で答えるのは `instructions.*` (64 KiB) と、オートループのカードの答え (16 KiB)。
- error の形が共通と違う口は、各節に書く。`desk.*` と `cards.triage` の `detail` は文の配列、`instructions.*` の `error` は `{code, message}`。
- 時刻は ms の整数。`federation-sites` だけは秒、`instructions` は ISO 8601 の文字列。
- `cache-control: no-store` を付ける。付けないのは `cards.list`、`cards.answer` のうち棚卸し以外、`federation-sites.*`。

## 補足

外のエージェント、本人の道具、出し手は、このリポジトリの外にある。呼ぶ側のコードは確かめていない。
「チェーン」の口も、今の実装は受け付けた所で答えて終わる。残りは読む口で確かめる。

## 委託のチェーン

`desk.submit`、`desk.retry`、`work.propose`、`proposals.run`、`*.instruct`、`tasks.submit` は、最後に同じ委託へ入る。
委託は、連合のタスク台帳 (以下、台帳) に 1 件を積み、各自の Nexus が受け取って進める。Cc は AI を動かさない。

```text
(受け付けた口の根)
├─ enqueue                     台帳へ 1 件積む
├─ review      after enqueue   精査。やってよいかを Nexus が決める
│  └─ assign × 試行の数 (上限 3、前の試行の後)   1 台の Nexus への割り当て
└─ work        after review    作業。精査が proceed のときだけ足す
   └─ assign × 試行の数 (上限 3、前の試行の後)   1 台の Nexus への割り当て
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `enqueue` | 受付の最後の単位 | 必須 | `task_id:文字列` | `project-missing`、`project-unregistered`、`ledger-unavailable` (どれも再試行不可)。`none` | 自分 | メモリへの書き込みだけ |
| `review` | `enqueue` | 必須 | `verdict:proceed・already-done, reason:文字列` | `needs-human`、`rejected`、`no-taker` (3 回とも断られた) は再試行不可、`none`。`no-result` は再試行不可、`unknown` | `assign` の集まり | 受け手を待つ時間に、上限は無い |
| `work` | `review` | 必須 | `summary:文字列, resultUrl:文字列か null, usage:{inputTokens, outputTokens} か null` | `runner-failed` (再試行不可、`partial`)、`no-taker` (再試行不可、`none`)、`no-result` (再試行不可、`unknown`) | `assign` の集まり | 同じ |
| `assign`。`key` は `assignment_id` | 前の `assign` | 任意 | `runnerId:文字列` と、親と同じ結果 | `declined`、`undelivered` (再試行可、`none`)。`lease-expired` (再試行不可、`unknown`) | Nexus への `task-assign` | 貸出は 5 分。Nexus の生存の知らせで 5 分ずつ延び、延長の回数に上限は無い |

- 深さは 3 (`work.propose` は 4)。単位の数は、根を入れて最大 10。受付の側の単位を足した最大は各節に書く。`assign` に渡す `unitLimit` は 1 とする。今のフレームは、Nexus の中の段を返さない。
- **AI の作業を二度実行しない。** `assign` をやり直してよいのは、AI が始まっていないと分かるとき、つまり届かなかった (`undelivered`) か、断られた (`declined`) ときだけとする。断った Nexus には同じ仕事を渡さない。
- 渡した後に結果が無いまま貸出が切れたら、`effect` を `unknown` として `no-result` で終える。やり直しは、人が作業の有無を確かめ、新しい `chain` で出す。
- 結果の再送は `assignment_id` で見分け、二度目は受け取るだけで台帳を変えない。持ち主でない相手、切れた貸出の結果は受けない。
- 失敗しても取り消す兄弟は無い (順に進むため)。`cancel` は `none`。取り消す口は無い。
- `timeoutMs` は 604800000 (7 日)。今は、受け手を待つ時間、貸出の延長、人の確認のどれにも期限が無いので、提案の承認の既定 (7 日) に合わせて置いた。実装のときに、段ごとの期限を足した値に直す。
- `durable` は `true` が要る。今の台帳はメモリだけで、Cc の再起動で消える。DB に残るのは、依頼と提案の行だけである。
- 同時に進める数は、台帳の側には上限が無い。Nexus が名乗る空きの数だけ渡す。
- `review` の結果は、`work` を始めてよいという判断にすぎない。呼び出し元は、完了として使わない。

台帳の `brief` は 8000 文字 (JS の長さ) まで。`brief` には本文のほかに見出しと工程の説明が入るので、どの受付も本文を 7000 文字までにする。
追加の指示を足して超えるときは、承認を使う前に 400 `launch_brief_too_long` で断る。台帳まで来た長すぎる仕事は、配らずに `failed` にする。

切り替え:

| 項目 | 内容 |
|---|---|
| 今の口 | 上の各口。受付、または台帳へ積んだ所で答え、その後は知らせない |
| 今の相手 | 画面 (`/desk` は 5 秒ごとに一覧を読む)、`cli`、`mcp`、本人の道具、出し手 |
| 変わること | 精査、作業、失敗、人の確認の要る所が push で届く。受付の応答は `pending` の封筒になる |
| 並べて動かす間 | 運び方が決まり、相手が全部移るまで、今の口を残す |

## desk.submit

| 項目 | 内容 |
|---|---|
| 目的 | 人や道具が、依頼を 1 件出す。Cc が対象を決め、Actio に登録し、委託する |
| 口 | `POST /v1/desk/requests` |
| 認証と認可 | 入口。だれの依頼かで、受け手が変わる (下) |
| 副作用 | `desk_requests` に 1 行。続けて Actio のタスク、台帳の 1 件、確認のカード、Discord の知らせ |
| `timeoutMs` / `retainMs` / `cancel` | 604800000 / 行は消さない / `none` |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `client_request_id` | 文字列 | どちらか 1 つ | 8〜100 文字の英数字・`-`・`_`。受付キーは `web:<値>` |
| `request_key` | 文字列 | どちらか 1 つ | `discord:<数字 1〜25>:<数字 1〜25>` か `web:<上と同じ形>`。120 文字まで |
| `body` | 文字列 | 必須 | 空白を除いて 1〜7000 文字 (JS の長さ) |
| `provider` | 文字列 | 任意 | `claude` (既定)、`codex` |
| `requester` | 文字列 | 任意 | 200 文字まで。既定は `web` (`request_key` なら `discord`) |
| `project` | 文字列 | 任意 | 1〜100 文字。略号か名前 |

知らない項目は断る。鍵で呼ぶときに使えるのは `client_request_id`、`body`、`provider` だけで、ほかを付けると 403 `operation_not_listed`。

- **持ち主の依頼** は、管理トークンの一致か、同じオリジンの画面からの SSO (solo は持ち主本人、org は owner / admin)。
- それ以外は、手元の loopback も含めて **外からの依頼** とし、`untrusted_input` を付けて積む。受けられるのは専用の組織ランナーだけで、無ければ待ち続ける。

応答: 202 (新しい) か 200 (再送)。`{request, existing:真偽}`。`request` は [`desk.list` の項目](#desklist-と-deskget)。

```text
desk-request
├─ route                       対象のプロジェクトを決める。決まらなければ人が選ぶ
├─ register    after route     Actio にタスクを作る
├─ enqueue     after register  ┐
├─ review      after enqueue   │ 「委託のチェーン」と同じ
├─ work        after review    ┘
└─ confirm     after work      人が結果を確かめ、Actio のタスクを閉じる
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `route` | - | 必須 | `project_code:文字列` | なし。決まらない間は、人を待って `running` のまま | 自分 (2 秒ごとに 1 件)、または [`desk.choose-project`](#deskchoose-project) の人 | 本文から決まれば次の巡回。人の待ちに期限は無い |
| `register` | `route` | 必須 | `task_reference:文字列` (`actio:<id>`) | なし。届かなければ 60 秒ごとにやり直す | Actio の `POST /api/tasks`。`desk:<依頼 ID>` で重ならない | 1 回の HTTP は上限 10 秒。やり直しに期限は無い |
| `confirm` | `work` (精査が `already-done` なら `review`) | 必須 | なし。Actio のタスクの状態が正本 | なし | 人。Cc は Actio を 60 秒ごとに読む | 期限は無い。カードの催促は 24 時間後から、24 時間ごと |

深さは 3、単位は最大 13。`work` と `confirm` は、精査の答えが出てから足す。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_request` | 400 | 形が合わない。`detail` は文の配列 | 直す |
| `request_key_reused` | 409 | 同じ受付キーで、本文・`provider`・`project` のどれかが違う。`request` に前の依頼 | 新しいキーで出す |
| `desk_disabled` | 503 | 旗が切で、受付済みの再送でもない | 旗を入れる |

状態 (`request.state` と `routing_issue`):

| 今の状態 | 意味 | 送り直し・次の手 |
|---|---|---|
| `accepted` | 対象と Actio の登録を進めている。`error` があれば、届かずにやり直している | 同じ要求は 200 で同じ依頼。`error` は待てば進む |
| `accepted` か `launch_failed` で `routing_issue: launch` | 渡せなかった、失敗した、人の判断が要る、断られた、台帳から消えた | 作業の有無を確かめて [`desk.retry`](#deskretry) |
| `accepted` で `routing_issue: project` | 対象が 1 つに決まらない | [`desk.choose-project`](#deskchoose-project) |
| `launching` | 台帳に積んだ。受け手を待っている (精査が通った後の待ちも含むことがある) | 待つ。渡せない理由は [`tasks.get`](#taskslist-と-tasksget)、ID は `spawn_id` |
| `running` | Nexus が 1 度は受け取った。精査の後の待ちも含む。`routing_issue: delivery` なら作業は済み、`confirm` を待っている | Actio のタスクを閉じると `finished` |
| `finished` | Actio のタスクが `done` か `cancelled` | 終わり |
| `launch_unknown` | TS 版が残した行だけにある。C++ 版は作らない | 次の巡回で台帳と照らす |

`routing_issue: delivery` は、作業中に登録済みのプロジェクトが消えた、または場所が変わったときにも付く。`error` の文で見分ける。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ受付キーで同じ中身を二度 | 202 の次に 200。依頼は 1 件。テスト済み: `desk_routes_test.cpp` |
| 本文から対象が決まり、最後まで成功する | `accepted` → `launching` → `running` → `finished`。台帳へは 1 件。テスト済み: `desk_test.cpp` |
| 受け手が断る | `launch_failed`、`routing_issue: launch`。自動では積み直さない。テスト済み: `desk_test.cpp` |
| 1 秒で終わらない (チェーン) | `route` と `register` の結果を入れた `pending`。残りは push |
| 全部が 1 秒以内に終わる (チェーン) | 起きない。`confirm` は人を待つ |

## desk.retry

| 項目 | 内容 |
|---|---|
| 目的 | 渡せなかった依頼を、人が台帳へ積み直す |
| 口 | `POST /v1/desk/requests/:id/retry-launch`。本文は読まない |
| 認証と認可 | **管理**。鍵では 403 `human_only` |
| 副作用 | 依頼を `accepted` に戻し、前の台帳の番号を外す。次の巡回で新しい 1 件を積む |

応答: 200 `{request}`。チェーンの形は `desk.submit` の `enqueue` から後ろと同じで、単位は、根を入れて最大 11。Actio のタスクは同じ物を使う。`pending` と失敗の扱いも同じ。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `launch_retry_unavailable` | 409 | 依頼が無い、または `routing_issue` が `launch` でない | `desk.get` で状態を見る |
| `desk_disabled` | 503 | 旗が切 | 旗を入れる |

二度押しは、`routing_issue` が消えているので 409 になる。積み直しは AI を新しく動かすので、「台帳に見つからない」という理由のときは、前の Nexus が動いていないことを人が確かめてから押す。

| 入力・状況 | 期待結果 |
|---|---|
| `routing_issue: launch` の依頼 | 200。`spawn_id`、`delivery`、`routing_issue`、`error` が null。テスト済み: `desk_routes_test.cpp` |
| 続けて二度 | 二度目は 409。テスト済み: `desk_routes_test.cpp` |

## desk.choose-project

| 項目 | 内容 |
|---|---|
| 目的 | 対象が決まらない依頼に、人がプロジェクトを選ぶ (`route` を終わらせる) |
| 口 | `POST /v1/desk/requests/:id/project` |
| 認証と認可 | 入口。鍵では 403 `human_only` |
| 副作用 | 依頼の対象を固定し、確認のカードを閉じる |

要求は `project` (文字列、必須、空白を除いて 1〜100 文字) だけ。登録済みの略号で、大文字と小文字は区別しない。応答は 200 `{request}`。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_project` | 400 | 形が合わない | 直す |
| `project_selection_unavailable` | 409 | 略号が無い、依頼が無い、`routing_issue` が `project` でない、ほかの更新と競った | `desk.get` の `projects` から選び直す |
| `desk_disabled` | 503 | 旗が切 | 旗を入れる |

送り直すと 409 になる。`desk.get` で `project_code` が入っていれば、前の要求が効いている。

| 入力・状況 | 期待結果 |
|---|---|
| ` MM ` | 登録済みの `mm` として 200。テスト済み: `desk_routes_test.cpp` |
| 二度目、登録の無い略号 | 409。テスト済み: `desk_routes_test.cpp` |

## desk.claim

| 項目 | 内容 |
|---|---|
| 目的 | 受け取ったランナーが、依頼の Actio の参照を確かめる |
| 口 | `POST /v1/desk/requests/:id/claim` |
| 認証と認可 | 入口。`session_id` が、台帳の貸出の持ち主と一致するときだけ |
| 副作用 | なし。受け取りの記録は台帳が持つ |

要求は `session_id` (文字列、必須、空白を除いて 1〜200 文字。中身はランナーの拠点 ID) だけ。応答は 200 `{task_reference:文字列}`。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_session` | 400 | 形が合わない | 直す |
| `claim_unavailable` | 409 | 依頼が `running` でない、貸出が無い、持ち主が違う | 待つか、やめる |
| `desk_disabled` | 503 | 旗が切 | 旗を入れる |

`running` になるのは Cc が台帳を見た時 (10 秒ごと) なので、受け取った直後は 409 になることがある。

| 入力・状況 | 期待結果 |
|---|---|
| 持ち主のランナー / 違うランナー | 200 / 409。テスト済み: `desk_routes_test.cpp` |

## desk.list と desk.get

| 項目 | 内容 |
|---|---|
| 目的 | 依頼の様子を読む |
| 口 | `GET /v1/desk/requests`、`GET /v1/desk/requests/:id` |
| 認証と認可 | 入口。だれの依頼でも見える |
| 副作用 | なし |

要求は `limit` (一覧だけ、任意)。1〜200 に丸め、既定は 50。整数でなければ 50。並びは新しい順。

応答: 一覧は 200 `{requests:[…]}`。1 件は 200 `{request, gen5Stage:null, projects, cards}`。`projects` (`{code, name}`) が入るのは `routing_issue` が `project` のときだけで、ほかは空。`cards` は `{id, card_kind, summary, state, priority, raised_at, closed_at}`。

| `request` の項目 | 型 | 内容 |
|---|---|---|
| `id`、`request_key`、`requester`、`body` | 文字列 | |
| `origin` / `provider` | 文字列 | `web`・`discord` / `claude`・`codex` |
| `state` | 文字列 | `accepted`、`launching`、`launch_unknown`、`running`、`finished`、`launch_failed` |
| `routing_issue` | 文字列か null | `project`、`launch`、`delivery`。null は、人の確認が要らない |
| `delivery` | 文字列か null | `sent` (積んだ)、`claimed` (受け取った)。`waiting`、`sending` は TS 版が残した行だけ |
| `spawn_id` | 文字列か null | 台帳のタスク ID。積むまで、積み直しの後は null |
| `project_code`、`task_reference`、`error` | 文字列か null | 決まる・登録する・知らせることができるまで null |
| `session_id`、`launch_deadline_at` | null | C++ 版は書かない。TS 版の行にだけ値がある |
| `discord_thread_id` | 文字列か null | スレッドを作ったときだけ |
| `links` | `{discord:null, web}` か null | `session_id` があるときだけ |
| `created_at`、`updated_at`、`revision`、`open_cards` | 整数 | |

エラーは 404 `not_found` (その依頼が無い) だけ。

| 入力・状況 | 期待結果 |
|---|---|
| `limit=0`、`limit=abc` | 1 件、50 件まで。テスト済み: `desk_routes_test.cpp` |
| 対象待ちの依頼の 1 件 | `projects` と `cards` が入る。テスト済み: `desk_routes_test.cpp` |

## work.propose

| 項目 | 内容 |
|---|---|
| 目的 | 出し手の AI や道具が、作業を提案する。持ち主が承認するまで始まらない |
| 口 | `POST /v1/instructions/desk-requests` |
| 認証と認可 | 直の loopback、または `write` の鍵。何を名乗っても、持ち主の確認待ちが 1 件できるだけ |
| 副作用 | `launch_proposals` に `agent-request` の 1 行と、管制カード (`agent-proposal`) |
| `timeoutMs` / `retainMs` / `cancel` | 1209600000 (14 日)。人の承認の既定 7 日に、作業の 7 日を足した / 行は消さない / `none`。持ち主は [`proposals.dismiss`](#proposalsdismiss) で見送れる |

| 項目 | 型 | 必須 | 値域 (どれも前後の空白を除いてから数える) |
|---|---|---|---|
| `request_id` | 文字列 | 必須 | 1〜100 文字。制御文字は不可 |
| `body` | 文字列 | 必須 | 1〜7000 文字 |
| `project` | 文字列 | 任意 | 1〜100 文字。**無いと、承認しても始められない** |
| `title` | 文字列 | 任意 | 1〜400 文字。既定は本文の最初の行 (120 文字まで) |
| `agent`、`issuer` | 文字列 | 任意 | `dots`、`duet`、`muse`、`grok`、`gemini`。両方あれば同じ値。既定は `dots`。`cli` と `mcp` では `agent` が必須 |
| `provider` | 文字列 | 任意 | `claude`、`codex`。確かめるだけで使わない |

応答: 202 (新しい) か 200 (同じ `request_id` が前にある)。`{proposal_id, request_id, kind, state, issuer, duplicate, launched:false, status:"pending_owner_approval", message, proposal}`。
`request_id` に返るのは**提案の ID** で、送った値ではない。`status` は固定で、今の状態は `state` に入る。`proposal` は `{id, kind, state, project, title, issuer, source_key}`。

```text
work-proposal
├─ record                      提案を 1 件作る
├─ approval    after record    持ち主が承認する
└─ execute     after approval  proposals.run の木 (同じ実行を指す)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `record` | - | 必須 | `proposal_id:文字列` | なし | 自分 | DB の書き込みだけ |
| `approval` | `record` | 必須 | `ticket_id, stages, commander` | `dismissed`、`approval-expired` (再試行不可、`none`) | 人。[`proposals.run`](#proposalsrun) か [`proposals.dismiss`](#proposalsdismiss) | 期限は既定 7 日、設定 `admin.launch_proposals_expire_days` で 1〜90 日。60 秒ごとに見る |
| `execute` | `approval` | 必須 | `proposals.run` の `data` | `proposals.run` と同じ | 自分の `proposals.run` | [委託のチェーン](#委託のチェーン) |

深さは 4、単位は最大 14。承認は提案ごとに 1 回なので、`run` の木と二重に実行しない。個別の催促は出さず、毎朝のまとめに載せる。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `{code:"invalid_body", message}` | 400 | JSON でない、64 KiB を超えた。ここだけ `error` がオブジェクト | 直す |
| `invalid_desk_request` | 400 | 値域に合わない、知らない項目 | 直す |
| `unknown_issuer`、`conflicting_issuer` | 400 | 知らない出し手、`agent` と `issuer` が違う | 直す |
| `loopback_required` | 403 | 直の loopback でも鍵でもない | 手元か鍵で呼ぶ |
| `control_session_required` | 403 | `session_id` を付けた | 外す |
| `launch_proposal_unavailable` | 503 | DB の失敗 | 同じ `request_id` で送り直す |

送り直しは安全である。ただし、同じ `request_id` で**違う中身を送っても 200 で、前の提案のまま**になる。中身を変えるときは新しい ID にする。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ `request_id` で違う本文 | 200、`duplicate: true`、前の提案。テスト済み: `launch_proposals_test.cpp` |
| 転送の印の付いた要求、tailnet からの鍵の無い要求 | 403。テスト済み: `launch_proposals_test.cpp` |
| 期限まで承認が無い | `expired`。テスト済み: `launch_proposals_test.cpp`。チェーンでは `approval` が `failed`、`execute` は `skipped` |
| 1 秒以内に全部終わる (チェーン) | 起きない。`approval` を待つ `pending` で答える |

## proposals.run

| 項目 | 内容 |
|---|---|
| 目的 | 持ち主が提案を承認し、委託を始める |
| 口 | `POST /v1/launch-proposals/:id/run` |
| 認証と認可 | 管理。鍵では 403 `human_only` |
| 副作用 | 本人の券を 1 枚使い、提案を `approved` → `launched` にし、台帳に 1 件積む。カードを閉じる |
| `timeoutMs` / `retainMs` / `cancel` | 604800000 / 行は消さない / `none` |
| 同時に進める数 | 台帳へ積む所は 1 本ずつ。後の要求は待つ |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `commander` | 文字列 | 必須 | `claude` (台帳の `provider` も `claude`)、`neon` (`agy`) |
| `stages` | 文字列の配列 | 任意 | `design`、`implement`、`refute` から 1 つ以上。重なりと順は直す。既定は全部 |
| `target` | 文字列か null | 任意 | `hq-pc` (既定)。`site:<拠点 ID>` は形が合えば 409 |
| `note` | 文字列か null | 任意 | 4000 文字まで。`cli` の入力は 2000 まで。承認の返事として台帳に渡すのは先頭 2000 文字 |
| `request_id` | 文字列か null | 任意 | 256 文字まで。制御文字は不可。既定は初回 `run:<提案 ID>`、やり直しは毎回新しい値 |

知らない項目は無視する。

応答: 200 `{proposal, launched:true, replayed:真偽, launch_origin:"self", spawn_id?}`。`spawn_id` は台帳のタスク ID で、今回積んだときだけ付く。`proposal` は [`proposals.list` の項目](#proposalslist-と-proposalstargets)。

```text
run-proposal
├─ approve                     券を使い、approved にする
├─ enqueue     after approve   ┐
├─ review      after enqueue   │ 「委託のチェーン」と同じ
└─ work        after review    ┘
```

`approve` は必須で、DB の書き込みだけ。結果は `ticket_id:文字列`、失敗の理由は無い (断るときは受付で断る)。深さは 3、単位は最大 11。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_launch_proposal_input` | 400 | 形が合わない。`message` に理由 | 直す |
| `launch_proposal_not_found` | 404 | 提案が無い | 一覧を読み直す |
| `launch_proposal_state_conflict` | 409 | `state` が `dismissed`、`expired`、`site_pending` | 新しく提案する |
| `launch_proposal_site_target_unavailable` | 409 | 拠点を名指しした | `hq-pc` にする |
| (文。`launch_failed` の理由) | 502 | 台帳へ積めなかった。`{error, proposal, launched:false, replayed}` | `proposal.launch_error` を直して、もう一度 |
| `launch_proposal_unavailable` | 503 | DB の失敗 | 一覧で `state` を見てから決める |

502 は結果不明ではない。台帳には積んでいない。ただし `proposal.state` が `approved` の 502 だけは、積んだかどうかが分からない (下)。

| 今の `state` | どうなるか | 送り直してよいか |
|---|---|---|
| `pending` | 承認して積む。期限が過ぎていても、`expired` になる前なら通る | よい。二度目は `launched` として答える |
| `launched` | 何もせず 200、`replayed: true` | よい |
| `launch_failed` | 新しい券で積む。同じ `request_id` なら積まずに前の失敗を返す | よい |
| `approved` | 積まずに 502、`replayed: true`。積んだ直後に DB へ書けなかった、または途中で落ちた行 | 送っても進まない。進める口も見送る口も無い |

`launched` は「台帳に積んだ」という意味で、作業の結果は提案に書かない。結果は [`tasks.get`](#taskslist-と-tasksget) (`launched_session_id` の `federation:` の後ろが ID) か [`remote-owner-entry.get`](#remote-owner-entryprogress-と-remote-owner-entryget) で読む。

| 入力・状況 | 期待結果 |
|---|---|
| `pending` を二度実行 | 200 の次に 200 `replayed: true`。台帳へは 1 件。テスト済み: `launch_proposals_test.cpp` |
| プロジェクトの無い提案 | 502、`launch_failed`。テスト済み: `launch_proposals_test.cpp` |
| 台帳が無くて失敗した後、もう一度 | 200。テスト済み: `launch_proposals_test.cpp` |
| 受け手がいない (チェーン) | `approve` と `enqueue` の結果を入れた `pending`。`review` は `running` のまま |
| Nexus が渡された後に落ちた (チェーン) | `work` は `failed` (`no-result`、`unknown`)、根は `failed`。自動では渡し直さない |

## proposals.dismiss

| 項目 | 内容 |
|---|---|
| 目的 | 持ち主が、提案を見送る |
| 口 | `POST /v1/launch-proposals/:id/dismiss` |
| 認証と認可 | 管理。鍵では 403 `human_only` |
| 副作用 | 提案を `dismissed` にし、カードを閉じる |

要求は `reason` (文字列か null、任意、1000 文字まで) だけ。本文が空でもよい。知らない項目は無視する。応答は 200 `{proposal}`。
エラーは `proposals.run` の 400、404、503 と同じ。409 `launch_proposal_state_conflict` は、`pending` 以外のすべて (`launch_failed` も) で返る。

送り直すと 409、`state: "dismissed"` になる。これは前の要求が効いた印である。

| 入力・状況 | 期待結果 |
|---|---|
| `pending` に理由を付けて | 200。空白を除いた理由が残る。テスト済み: `launch_proposals_test.cpp` |
| `launch_failed` の提案 | 409。テスト済み: `launch_proposals_test.cpp` |

## proposals.list と proposals.targets

| 項目 | 内容 |
|---|---|
| 目的 | 起動の提案と、選べる実行先を読む |
| 口 | `GET /v1/launch-proposals`、`GET /v1/launch-proposals/targets` |
| 認証と認可 | 読む口だが**管理**。`read` の鍵は `proposals.list` だけ |
| 副作用 | なし |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `state` | 文字列 | 任意 | `pending`、`site_pending`、`approved`、`launched`、`launch_failed`、`dismissed`、`expired` |
| `kind` | 文字列 | 任意 | `owner-task`、`kaizen-fix`、`agent-request` |
| `limit` / `offset` | 数 | 任意 | 1〜500 に丸め、既定 200 / 0 以上に丸め、既定 0。数でなければ既定 |

応答: 200 `{proposals, targets, limit, offset}` (新しい順) と 200 `{targets}`。`targets` はいつも 1 件で、`{target:"hq-pc", kind:"hq-pc", label, site_id:null, selectable:true, reason:null}`。

| `proposal` の項目 | 型 | 内容 |
|---|---|---|
| `id`、`kind`、`source_key`、`title`、`body`、`state` | 文字列 | |
| `project`、`task_reference`、`preferred_target`、`origin_ref`、`issuer` | 文字列か null | 出し手が付けなければ null |
| `selected_stages`、`selected_commander`、`selected_target`、`run_note`、`ticket_id` | 配列 / 文字列か null | 実行するまで null。`run_note` はメモが無ければ null |
| `launched_session_id` | 文字列か null | `federation:<台帳のタスク ID>`。`launched` のときだけ |
| `launch_error` / `dismiss_reason` | 文字列か null | `launch_failed` / 理由を付けた `dismissed` のときだけ |
| `target_site_id`、`site_proposal_id`、`hq_proposal_id` | 文字列か null | TS 版の行にだけ値がある |
| `created_at`、`updated_at`、`expires_at` | 整数 | |

エラー: 400 `invalid_launch_proposal_input` (知らない `state` か `kind`)、503 `launch_proposal_unavailable`。`state` と `kind` は、空なら絞らない。

| 入力・状況 | 期待結果 |
|---|---|
| トークンが無い / 違う | 401 / 403。テスト済み: `launch_proposals_test.cpp` |
| `limit=0`、`limit=abc` | 1 件、200 件まで。テスト済み: `launch_proposals_test.cpp` |

## owner-tickets.list

| 項目 | 内容 |
|---|---|
| 目的 | 実行のたびに使った本人の券を、後から確かめる。券を作る口は無い |
| 口 | `GET /v1/owner-tickets` |
| 認証と認可 | 管理。一覧に無いので、鍵では使えない |
| 副作用 | なし |

要求は `proposal_id` (任意) と、`proposals.list` と同じ `limit`、`offset`。

応答: 200 `{tickets, limit, offset}` (新しい順)。項目は `{id, issued_at, issued_via, evidence, issued_by, proposal_id, request_id, project, consumed_at, launched_session_id}`。
`project` は提案に無ければ、`launched_session_id` は台帳へ積めるまで null。

| `issued_via` | `evidence` | 入口 |
|---|---|---|
| `card-approval` | `admin-token` | `proposals.run`。`kind` が `owner-task` 以外 |
| `web-instruction` | `admin-token` | `proposals.run`。`kind` が `owner-task` |
| `widget-instruction` | `widget-caller+owner-device` | `owner-entry.instruct` |
| `remote-instruction` | `remote-caller-token` | `remote-owner-entry.instruct` |

エラーは 503 `owner_ticket_unavailable` (DB の失敗) だけ。無い `proposal_id` は空の 200。

| 入力・状況 | 期待結果 |
|---|---|
| `proposal_id` で絞る、無い ID | その提案の券、空。テスト済み: `launch_proposals_test.cpp` |

## owner-device-keys

`owner-device-keys.list`、`owner-device-keys.issue`、`owner-device-keys.revoke` をまとめる。

| 項目 | 内容 |
|---|---|
| 目的 | 本人のウィジェットが書くときに使う、端末ごとの鍵を配る・止める |
| 口 | `GET /v1/owner-device-keys`、`POST /v1/owner-device-keys`、`POST /v1/owner-device-keys/:id/revoke` |
| 認証と認可 | 3 つとも管理。鍵では使えない |
| 副作用 | 発行は 1 行を足す。失効は時刻を書く |

要求は、発行だけが `name` (文字列、必須、空白を除いて 1〜80 文字、制御文字は不可)。失効は本文を読まない。

応答: 一覧は 200 `{keys}`、発行は 201 `{key, device_key}`、失効は 200 `{key}`。`key` は `{id, name, issued_at, revoked_at, last_used_at}` で、後の 2 つは、失効・使用の前は null。
`device_key` が平文の鍵で、**この応答でしか見られない**。Cc は SHA-256 だけを残す。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_owner_device_key_input` | 400 | 名前が合わない | 直す |
| `owner_device_key_not_found` | 404 | その鍵が無い | 一覧を読み直す |
| `owner_device_key_unavailable` | 503 | DB の失敗 | 一覧で確かめる |

発行の送り直しは、別の鍵がもう 1 本できる。応答を受け損ねた鍵は、一覧から見つけて失効させる。失効は何度送っても同じで、最初の時刻が残る。

| 入力・状況 | 期待結果 |
|---|---|
| 発行の後の一覧 | 平文も SHA-256 も出ない。テスト済み: `launch_proposals_test.cpp` |
| 二度の失効 | どちらも 200、同じ時刻。テスト済み: `launch_proposals_test.cpp` |

## owner-entry.instruct と remote-owner-entry.instruct

| 項目 | 内容 |
|---|---|
| 目的 | 持ち主本人が、離れた所から作業を頼む。提案と承認を 1 回で済ませる |
| 口 | `POST /v1/owner-entry/instructions` (ウィジェット)、`POST /v1/remote-owner-entry/instructions` (リモート MCP) |
| 認証と認可 | 本人の道具の鍵。ウィジェットは、端末の鍵 `x-concordia-owner-device` も要る |
| 副作用 | `owner-task` の提案 (同じ `task_reference` の物があればそれ) を作り、`proposals.run` と同じ事をする。答えの控えを残す |
| 同時に進める数 | 本人の入口の書く口 (`create-task` も) を合わせて 1 本ずつ |

| 項目 | 型 | 必須 | 値域 (ウィジェット / リモート) |
|---|---|---|---|
| `request_id` | 文字列 | 必須 | UUID / 1〜128 文字 |
| `project` | 文字列 | 必須 | 1〜128 文字。登録済みの略号か名前 |
| `text` | 文字列 | 必須 | 1〜7000 文字 |
| `task_reference` | 文字列か null | 任意 | 1〜256 文字 |
| `stages`、`commander` | | 任意 | `proposals.run` と同じ。`commander` の既定は `claude` |
| `title`、`note`、`target`、`issuer` | 文字列か null | 任意 | リモートだけ。400、4000 文字まで、`proposals.run` と同じ、1〜64 文字 |

知らない項目は断る。`text` が前の提案の本文と違えば、追加の指示として渡す。`issuer` は記録するだけで、できる事は変わらない。

応答: 200 `{ok:true, request_id, status:"launched", proposal_id, ticket_id, launch_origin:"self", owner_entry, session_id, spawn_id?, replayed}`。
`owner_entry` は `widget` か `remote-mcp`。`session_id` は `federation:<台帳のタスク ID>`。リモートには `issued_via`、`evidence`、`stages`、`commander`、`target`、`issuer` も付く。

チェーンの形は `proposals.run` の頭に、提案を作る `propose` (必須、DB の書き込みだけ、結果は `proposal_id`) を足した物。深さは 3、単位は最大 12。`pending` と失敗の扱いは `proposals.run` と同じ。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_owner_entry_instruction` / `invalid_remote_owner_entry_instruction` | 400 | 形が合わない | 直す |
| `invalid_launch_proposal_input` | 400 | `stages`、`commander`、`target` が合わない | 直す |
| `unknown_project` | 400 | 登録が無い。`project` に送った値 | `owner-entry.options` で確かめる |
| `widget_caller_token_required` / `remote_caller_token_required` | 401 | 道具の鍵が無い | 付ける |
| `…_caller_token_mismatch`、`…_caller_token_not_configured` | 403 | 違う、Cc に設定が無い | 設定を直す |
| `owner_device_key_rejected` | 403 | 端末の鍵。`reason` は `no_active_keys`、`missing`、`invalid`、`revoked` | 鍵を配り直す |
| `launch_proposal_state_conflict` | 409 | `task_reference` の提案が、見送りか期限切れ | `task_reference` を外して出す |
| `launch_proposal_site_target_unavailable` | 409 | 拠点を名指しした (リモートだけ) | `target` を外す |
| (文) | 502 | 積めなかった。`{ok:false, error, request_id, status:"launch_failed", proposal_id, ticket_id}` | **新しい** `request_id` で出す |
| `owner_entry_receipts_unavailable`、`launch_proposal_unavailable`、`owner_device_key_unavailable` | 503 | DB の失敗 | 同じ `request_id` で送り直す |

同じ `request_id` には、控えた最初の答え (200 も 502 も) を返す。中身が違っても見比べない。400、409、503 は控えない。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ `request_id` を二度 | 同じ答え。台帳へは 1 件。テスト済み: `launch_proposals_test.cpp` |
| 31 文字の道具の鍵 | 403 `remote_caller_token_not_configured`。テスト済み: `launch_proposals_test.cpp` |
| `spawn_id` の状態を見る | [`remote-owner-entry.get`](#remote-owner-entryprogress-と-remote-owner-entryget)。テスト済み: `launch_proposals_test.cpp` |

## owner-entry.create-task

| 項目 | 内容 |
|---|---|
| 目的 | 本人がウィジェットから、Actio のタスクを作る。実装の種類なら、起動の提案も作る |
| 口 | `POST /v1/owner-entry/tasks` |
| 認証と認可 | 本人の道具の鍵と、端末の鍵 |
| 副作用 | Actio のタスク 1 件、実装の種類なら `pending` の提案 1 件、答えの控え |
| `timeoutMs` / `retainMs` / `cancel` | 600000 (10 分)。Actio の一覧の頁の数で変わるので、余裕を見て置いた / 控えは消さない / `none` |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `request_id` | UUID | 必須 | |
| `project` | 文字列 | 必須 | 1〜128 文字。登録済みの略号か名前 |
| `title` / `body` | 文字列 | 必須 | 1〜400 / 1〜15000 文字 |
| `kind` | 文字列 | 任意 | 1〜50 文字。既定は `実装` |
| `due_at` | 文字列か null | 任意 | 時差の付いた ISO 8601 |

応答: 201 `{ok:true, request_id, reference, project, repo_path, kind, status, proposal_id?}`。`reference` は `actio:<id>`。`proposal_id` は、`kind` が `実装`、`implement`、`implementation`、`feature` (大文字と小文字は区別しない) のときだけ付く。

```text
owner-task
├─ register                    Actio にタスクを作る
└─ propose    after register   起動の提案を作る (実装の種類のときだけ足す)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `register` | - | 必須 | `reference:文字列, status:文字列` | `task-store-failed` (再試行可、`unknown`) | Actio の `GET /api/tasks` (全部の頁) と `POST /api/tasks` | HTTP 1 回の上限は 10 秒。1 つの操作に、場所の照会と本人の確かめが付く |
| `propose` | `register` | 必須 | `proposal_id:文字列` | `store-failed` (再試行可、`none`) | 自分 | DB の書き込みだけ |

深さは 2、単位は最大 3。今の口は全部を待って答えるので、Actio が遅いと 30 秒の答えの期限を超える。503 の後も作業は続く。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_owner_entry_task`、`unknown_project` | 400 | 形、プロジェクト | 直す |
| `actio_task_store_unavailable` | 503 | Actio の設定が無い | 設定する |
| `owner_entry_task_failed` | 503 | Actio の失敗。理由は返さない | 同じ `request_id` で送り直す |

ほかの 401、403、503 は `owner-entry.instruct` と同じ。`owner-entry:widget:<request_id>` を Actio の出所の名前にするので、送り直しても増えない。
ただし、Actio のタスクだけができて失敗した後に、題や本文を変えて同じ `request_id` で送ると、Actio 側の食い違いで失敗が続く。

| 入力・状況 | 期待結果 |
|---|---|
| Actio の失敗の後に送り直す | 503 の次に 201。テスト済み: `launch_proposals_test.cpp` |
| `kind: "調査"` | 201。`proposal_id` は無い。テスト済み: `launch_proposals_test.cpp` |
| 1 秒以内に終わる / 1 秒を超える (チェーン) | 終端の封筒 1 つ / `pending` の後、`register` と `propose` が push で届く |
| 途中で Actio が失敗する (チェーン) | `register` が `failed`、`propose` は足さない、根は `failed` |

## owner-entry.options と owner-entry.session-input

| 項目 | 内容 |
|---|---|
| 目的 | ウィジェットの選択肢を読む / 動いているセッションへの追加の指示 (C++ 版では受けられない) |
| 口 | `GET /v1/owner-entry/options`、`POST /v1/owner-entry/session-inputs` |
| 認証と認可 | 本人の道具の鍵。後者は端末の鍵も要る |
| 副作用 | なし |

`options` の応答は 200 `{projects:[{code, project}], sessions:[], commanders:["claude","neon"]}`。Cc はセッションを持たないので、`sessions` はいつも空。
`session-input` は `request_id` (UUID)、`session_id` (1〜128 文字)、`text` (1〜4000 文字) を確かめ、合えば必ず 404 `session_not_found`、合わなければ 400 `invalid_owner_entry_session_input`。

| 入力・状況 | 期待結果 |
|---|---|
| 道具の鍵だけで `options` | 200。テスト済み: `launch_proposals_test.cpp` |
| 正しい形の `session-input` | 404。テスト済み: `launch_proposals_test.cpp` |

## remote-owner-entry.progress と remote-owner-entry.get

| 項目 | 内容 |
|---|---|
| 目的 | 本人のリモート MCP が、提案と、その先の台帳の状態を読む |
| 口 | `GET /v1/remote-owner-entry/progress`、`GET /v1/remote-owner-entry/proposals/:id` |
| 認証と認可 | 本人の道具の鍵 (`x-concordia-remote-caller`)。`owner-task` 以外の提案も見える |
| 副作用 | なし |

要求 (`progress` だけ): `state`、`kind`、`limit`、`offset` は `proposals.list` と同じ。`project` は略号か名前で、付けると新しい 200 件の中から探す。

応答: 1 件は 200 `{proposal, session:null, task}`。一覧は 200 `{items:[同じ形], counts, limit, offset}`。`counts` は `total` と、`state` ごとの数で、**返した頁の中の数**である。
`task` は [`tasks.get`](#taskslist-と-tasksget) の `task` と同じ。まだ積んでいない、または Cc の再起動で台帳から消えたときは null。`launched` なのに null なら、作業の結果は分からない。

エラー: 400 `invalid_launch_proposal_input`、404 `launch_proposal_not_found`、503 `launch_proposal_unavailable` と、道具の鍵の 401・403。

| 入力・状況 | 期待結果 |
|---|---|
| 実行した提案の 1 件 | `task.state` が `queued`。テスト済み: `launch_proposals_test.cpp` |
| 無い `project` | 空の `items`、`total: 0`。テスト済み: `launch_proposals_test.cpp` |

## cards.list

| 項目 | 内容 |
|---|---|
| 目的 | 人の判断と作業を待つカードを読む。1 枚だけを読む口は無い |
| 口 | `GET /v1/control/cards` |
| 認証と認可 | 入口。持ち主の付いたカードは、持ち主本人と管理者にだけ見える |
| 副作用 | なし |

要求は `state` (任意): `open` (既定)、`closed`、`discarded`、`all` (`open` と `closed`)。知らない値は `open` として扱う。
`open` は全部を古い順に、ほかは新しい順に 100 枚まで返す。100 枚に切った後で見えないカードを除くので、100 枚より少なくても続きがありうる。

応答: 200 `{cards, discarded_count}`。`discarded_count` は、見えないカードも数える。

| `card` の項目 | 型 | 内容 |
|---|---|---|
| `id`、`source_kind`、`source_key`、`summary` | 文字列 | `source_kind` で、答える口が決まる ([`cards.answer`](#cardsanswer)) |
| `card_kind` / `state` / `priority` | 文字列 | `human_action`・`human_judgment` / `open`・`closed`・`discarded` / `high`・`normal`・`low` |
| `human_action`、`session_id`、`project`、`link` | 文字列か null | 出所が付けなければ null |
| `closed_at`、`close_reason` | 整数、文字列か null | `closed` のときだけ |
| `discarded_at`、`discard_reason` | 整数、文字列か null | `discarded` のときだけ。理由は `session_inactive`、`session_unresolved` |
| `assignee`、`remind_at`、`reminder_text`、`card_group` | 文字列、整数か null | 捌きの結果。`remind_at` は、開いた時に 24 時間後を入れる |
| `triaged_by`、`triaged_at` | 文字列、整数か null | 捌くまで null |
| `owner_user_id` | 文字列か null | null は、だれでも見えるカード |
| `raised_at`、`created_at`、`updated_at` | 整数 | |

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `cards_unavailable` | 503 | DB が無い | 設定する |
| `cards_unreadable` | 500 | 読めなかった | もう一度読む |

| 入力・状況 | 期待結果 |
|---|---|
| 名乗らない人と持ち主 | 持ち主付きのカードは、持ち主にだけ見える。テスト済み: `routes_test.cpp` |
| `state=bogus` | `open` と同じ。テスト済み: `routes_test.cpp` |

## cards.triage と cards.done

| 項目 | 内容 |
|---|---|
| 目的 | カードの優先度・担当・催促を決める / 人の作業のカードを「済み」にする |
| 口 | どちらも `PATCH /v1/control/cards/:id`。`done: true` があれば `cards.done` |
| 認証と認可 | 入口。持ち主の付いたカードは、持ち主本人と管理者だけ (ほかの人には 404)。`cards.done` は、鍵では 403 `human_only` |
| 副作用 | カードの捌き / カードを閉じる |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `priority` | 文字列 | 任意 | `high`、`normal`、`low` |
| `assignee`、`group` | 文字列か null | 任意 | 100 文字まで。空は null |
| `remind_at` | 文字列か null | 任意 | 時差の付いた ISO 8601。null で催促を止める |
| `reminder_text` | 文字列か null | 任意 | 400 文字まで。空は null |
| `done` | 真偽 | 任意 | `true` のとき、上の項目は黙って無視する |
| `actor` | 文字列 | 任意 | 100 文字まで。既定は `web` |

知らない項目は断る。`actor` は記録にだけ使う。鍵の `cards.triage` には `actor` が無いので、付けると 403 `operation_not_listed`。
`triaged_by` は、画面の会話の AI なら `ai:cc-ai`、それ以外は鍵の AI も含めて `human:<actor>` になる。

応答: 200 `{card}` ([`cards.list` の項目](#cardslist))。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_request` | 400 | 形が合わない、変更が無い。`detail` は文の配列 | 直す |
| `not_found` | 404 | 無い、見えない | 一覧を読み直す |
| `card_closed` | 409 | もう開いていない | 不要 |
| `resolve_at_source` | 409 | `done` にできない出所。できるのは `human-command` と、提案の無い `kaizen-proposal` だけ | 出所の口で解決する |
| `cards_unavailable` | 503 | DB が無い | 設定する |

捌きは、最後に送った値が残る。送り直してよい。`done` の二度目は 409 `card_closed` で、前の要求が効いた印である。

| 入力・状況 | 期待結果 |
|---|---|
| 担当・催促・まとめ先を変える | 200。テスト済み: `desk_routes_test.cpp` |
| 依頼窓口のカードに `done` | 409 `resolve_at_source`。テスト済み: `desk_routes_test.cpp` |
| 見えない人 | 404。テスト済み: `desk_routes_test.cpp` |

## cards.answer

| 項目 | 内容 |
|---|---|
| 目的 | 人が判断カードに答える |
| 口 | `POST /v1/control/cards/:id/answer` |
| 認証と認可 | カードの出所で変わる (下)。どの出所も、鍵では 403 `human_only` |
| 副作用 | 答えを記録する。出所によってカードを閉じ、後の処理を始める |

要求は `answer` (文字列、必須) だけ。`content-type` は JSON。

出所ごとに、次の順で 1 か所だけが答える。前の 2 つは、自分のカードでなければ次へ回す。

| 順 | `source_kind` の頭 | 受け持ち | 答えられる人 | `answer` の値域 | 答えた後 |
|---|---|---|---|---|---|
| 1 | `actio-triage:` | Actio の棚卸し | 管理者 | `対象を cancelled にする`、`保留する` | カードを閉じる。Actio への反映は、裏の巡回が後で行う |
| 2 | `auto-loop:` | オートループ | 管理トークン、カードの持ち主 | 1〜2000 文字。「承認」「断る」「承認: 条件の文」 | カードを閉じ、巡回を前倒しする。承認は台帳への 1 件になる |
| 3 | `nexus-judgment:` | Nexus の判断 | カードの持ち主本人だけ。管理者でも、本人でなければ断る | 1〜2000 文字 | カードは開いたまま。Nexus が `GET /v1/nexus/answers` で取りに来て、次の報告で閉じる |
| - | それ以外 | 3 が断る | - | - | 409 `not_nexus_card` |

棚卸しやオートループの部品が動いていないときも、そのカードは 3 へ回り、409 `not_nexus_card` になる。
依頼窓口と提案のカードには、この口で答えない。[`desk.choose-project`](#deskchoose-project)、[`desk.retry`](#deskretry)、[`proposals.run`](#proposalsrun) を使う。

応答:

| 出所 | status | 本文 |
|---|---|---|
| 棚卸し | 200 | `{ok:true, answer_text}` |
| オートループ | 200 | `{ok:true, decision, answered_at}`。`decision` は `approved`、`declined` |
| Nexus | 201 | `{ok:true, answer_id, answered_at}`。`answered_at` は ISO 8601 |

| 出所 | `code` | status | 条件 | 復旧 |
|---|---|---|---|---|
| 棚卸し | 文 | 400 / 403 / 404 / 409 / 415 | 選択肢でない / 管理者でない / 質問が無い / 回答済み / JSON でない。`error` は日本語の文 | 文に従う |
| オートループ | `invalid_body` | 400 | 形が合わない、`answer` 以外がある。`detail` は無い | 直す |
| オートループ | `admin_token_required` / `admin_token_mismatch`・`admin_token_not_configured` | 401 / 403 | 持ち主の無いカードに、管理トークンが無い / 違う | トークンを付ける |
| オートループ | `owner_only`、`cross-site request` | 403 | 持ち主でない、ほかのサイトの画面から | 本人が答える |
| オートループ | `card_not_open` | 409 | 答えた、聞く意味が無くなった | 不要 |
| オートループ | `too_large`、`application/json required` | 413 / 415 | 16 KiB を超えた、JSON でない | 直す |
| オートループ | `answer_unclear` | 422 | 承認とも断りとも読めない。カードは開いたまま | 書き直す |
| オートループ | `auto_loop_disabled` | 503 | 旗 `CONCORDIA_AUTO_LOOP` が切 | 旗を入れる |
| Nexus | `invalid_body` | 400 | 形が合わない。`detail` は `body.answer: required` のような文 | 直す |
| Nexus | `owner_only` | 403 | 持ち主でない。拠点と利用者の対応が無いカードも、だれも答えられない | 本人が答える |
| Nexus | `card_not_found` / `card_not_open`・`not_nexus_card` | 404 / 409 | 無い / 開いていない・この口のカードでない | 一覧を読み直す |
| Nexus | `unsupported_media_type` / `answers_unavailable` | 415 / 503 | JSON でない / DB が無い | 直す |

人の承認を待つ期限は、どの出所にも無い。催促は、24 時間後から 24 時間ごとに出す (23 時〜5 時は出さず、同じカードは 30 分以上あける)。持ち主の付いたカードは、本人の Web Push にだけ届く。オートループが同時に聞くカードは 5 枚まで。

| 今の状態 | 送り直すとどうなるか |
|---|---|
| 棚卸し・オートループ。開いている | 1 回目だけが効く |
| 棚卸し・オートループ。答えた後 | 409。答えは変えられない |
| Nexus。開いていて、まだ取りに来ていない | 201。中身が同じなら `answer_id` も同じ。変えたら、新しい `answer_id` の答えに置き換わる |
| Nexus。取りに来た後で、まだ開いている | 201。新しい `answer_id` の答えになる |

| 入力・状況 | 期待結果 |
|---|---|
| 棚卸しのカード: 管理者、知らない人、選択肢でない文 | 200、403、400。二度目は 409。テスト済み: `taskflow_routes_test.cpp` |
| オートループのカード: 持ち主、鍵の AI、名乗らない手元 | 200、403、403。テスト済み: `auto_loop_flow_test.cpp` |
| Nexus のカード: 持ち主、管理者 | 201、403。カードは開いたまま。テスト済み: `nexus_intake_test.cpp` |
| `GET` | 405。テスト済み: `nexus_intake_test.cpp` |

## tasks.submit

| 項目 | 内容 |
|---|---|
| 目的 | 提案と承認を通さずに、台帳へ仕事を直に積む |
| 口 | `POST /v1/federation/tasks` |
| 認証と認可 | **管理**。鍵では 403 `human_only` |
| 副作用 | 台帳に 1 件。空いた Nexus があれば、答える前に渡る |
| `timeoutMs` / `retainMs` / `cancel` | 604800000 / Cc が動いている間 / `none` |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `project`、`provider` | 文字列 | 必須 | 空白を除いて 1〜100 文字。登録があるかは確かめない |
| `brief` | 文字列 | 必須 | 空白を除いて 1〜8000 文字 |
| `data_class` | 文字列 | 必須 | `public`、`internal`、`confidential`、`customer-data`、`personal-data`。`personal-data` は `approval` が無ければ、専用の組織ランナーだけが受ける |
| `approval` | 文字列 | 任意 | 1〜2000 文字。`personal-data` のときだけ。人が承認した文で、だれが承認したかは管理トークンの証明から決める |
| `untrusted_input` | 真偽 | 必須 | `true` なら、専用の組織ランナーだけが受ける |
| `stage` | 文字列 | 任意 | `review` (既定)、`work`。`work` は精査を飛ばす |

応答: 201 `{ok:true, task}` ([`tasks.list` の項目](#taskslist-と-tasksget))。`brief` は返さない。

チェーンの形は[委託のチェーン](#委託のチェーン)そのもの。深さは 3、単位は最大 10。`stage` が `work` なら `review` を足さず、`work` は `enqueue` の後に始める。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | 形が合わない、知らない項目 | 直す |
| `admin_token_required` など | 401 / 403 | 管理トークンが無い、違う | トークンを付ける |
| `task ledger is unavailable` | 503 | 連合の待ち受けが切 | 設定する |

送り直しを見分ける ID は無い。切断や 503 の後は、必ず `tasks.list` で確かめてから送る。

| 入力・状況 | 期待結果 |
|---|---|
| 正しい要求 | 201、`queued`、`review`。本文は出ない。テスト済み: `routes_test.cpp` |
| 8001 文字の `brief`、知らない項目 | 400。テスト済み: `routes_test.cpp` |
| 受け手がすぐ取り、1 秒以内に終わる / 終わらない (チェーン) | 終端の封筒 / `enqueue` の結果を入れた `pending`、残りは push |
| Nexus が断る (チェーン) | その `assign` は `failed` (`declined`)。別の Nexus の `assign` を足し、`review` は続く |

## tasks.list と tasks.get

| 項目 | 内容 |
|---|---|
| 目的 | 台帳の仕事と、受け手の様子を読む |
| 口 | `GET /v1/federation/tasks`、`GET /v1/federation/tasks/:id` |
| 認証と認可 | 閲覧 |
| 副作用 | なし |

応答: 一覧は 200 `{tasks, runners}` (古い順、上限は無い)。1 件は 200 `{task, runners}` で、**`runners` の形が違う**: 待っている間だけ `{runnerId, reason}` を並べ、ほかは空。

| `task` の項目 | 型 | 内容 |
|---|---|---|
| `taskId`、`project`、`provider` | 文字列 | |
| `state` | 文字列 | `queued`、`leased`、`done`、`failed`、`needs-human`、`rejected` |
| `stage` / `dataClass` | 文字列 | `review`・`work` / `tasks.submit` の `data_class` と同じ |
| `untrustedInput` | 真偽 | |
| `runnerId`、`leaseExpiresAt` | 文字列、整数か null | `leased` のときだけ |
| `attempts` | 整数 | 今の段で渡した回数。精査が通ると 0 に戻る |
| `verdict` | `{verdict, reason}` か null | 精査の前は null。`proceed`、`already-done`、`needs-human`、`reject` |
| `result` | `{outcome, summary, resultUrl, usage}` か null | 結果の前は null。`done`、`failed`、`declined`。`resultUrl` と `usage` は、受け手が付けなければ null |
| `declinedBy` | 文字列の配列 | 断った Nexus |
| `approval` | `{cardId, scope}` | 人の承認で積んだときだけ付く。`irreversible`、`data`、`cost`、`public`、`secret`、`product`、`other` |
| `createdAt` | 整数 | |

一覧の `runners` は `{runnerId, kind, declaredKind, connected, active, capacity, providers, projects, contracts, dataClassMax}`。`kind` は `personal`、`org-dedicated`。`contracts` は `org-key`、`subscription`。
渡せない `reason` は `disconnected`、`full`、`contract`、`provider`、`project`、`data-class`、`untrusted-needs-dedicated`、`approval-required`、`declined`。渡せるのは `eligible`。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `loopback_only` | 403 | 管理者でも手元でもない | サインインする |
| `task_not_found` | 404 | 無い。Cc の再起動で消えた物も同じ | 作業の有無は、受け手の側で確かめる |
| `task ledger is unavailable` | 503 | 連合の待ち受けが切 | 設定する |

| 入力・状況 | 期待結果 |
|---|---|
| loopback でない相手、公開側 | 403。テスト済み: `routes_test.cpp` |
| 受け手のいない待ち | `runners` は空。テスト済み: `routes_test.cpp` |

## federation-sites.list

| 項目 | 内容 |
|---|---|
| 目的 | 連合の拠点と、つながっているかを読む |
| 口 | `GET /v1/federation` |
| 認証と認可 | 閲覧。一覧に無いので、鍵では使えない |
| 副作用 | なし |

応答: 200 `{listener_enabled:true, sites}`。登録の古い順。

| 項目 | 型 | 内容 |
|---|---|---|
| `site_id` | 文字列 | |
| `name`、`site_version`、`villa_pc_id` | 文字列か null | 付けていない、つながったことが無い、対応が無いとき null |
| `status` / `connection` | 文字列 | `active`・`revoked` / `online`・`offline` |
| `connected_at` | 整数か null | `online` のときだけ |
| `last_seen_at`、`last_connected_at`、`revoked_at` | 整数か null | まだなら null |
| `departments` | 文字列の配列 | 読むだけ。書くのは Nexus の側 |
| `created_at` | 整数 | |

エラー: 403 `loopback_only`、503 `federation_unavailable` (待ち受けが切。`listener_enabled` が `false` の応答は無い)。
`/v1/federation/` のほかの道 (TS 版の `site`、`listener`、`sites/:id/projects` など) は、404 `not_found` に `reason` を付けて答える。

| 入力・状況 | 期待結果 |
|---|---|
| つながった拠点と、登録だけの拠点 | `online` と `offline`。テスト済み: `federation_sites_test.cpp` |
| 公開側で管理者でない人 | 403。テスト済み: `federation_sites_test.cpp` |

## federation-sites.create と federation-sites.revoke

| 項目 | 内容 |
|---|---|
| 目的 | 拠点を登録し、つなぐための鍵を配る / 拠点を失効させる |
| 口 | `POST /v1/federation/sites`、`POST /v1/federation/sites/:id/revoke` |
| 認証と認可 | 管理。一覧に無いので、鍵では使えない |
| 副作用 | 登録簿に 1 行と新しい鍵 / 失効の印を付け、接続を切り、その拠点の観測を忘れる |

要求 (登録だけ): `site_id` (文字列、必須。英小文字と数字と `-` で 2〜64 文字、頭は `-` 以外) と `name` (文字列か null、任意、200 文字まで)。知らない項目は無視する。失効は本文を読まない。

応答: 登録は 201 `{ok:true, site_id, token}`。`token` の平文は、この応答でしか見られない。失効は 200 `{ok:true, site_id}`。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body` | 400 | 形が合わない | 直す |
| `site_exists` | 409 | 同じ ID がある。失効した物も含む | 別の ID にする |
| `site_not_found_or_already_revoked` | 404 | 無い、または失効済み | 一覧で確かめる |
| `federation_unavailable` | 503 | 待ち受けが切 | 設定する |

登録の応答を受け損ねたら、送り直しても 409 で、鍵は取り出せない。その拠点を失効させ、別の ID で登録する。失効の二度目は 404 で、前の要求が効いた印である。

| 入力・状況 | 期待結果 |
|---|---|
| 登録した鍵 | 照合が通る。同じ ID の二度目は 409。テスト済み: `federation_sites_test.cpp` |
| トークンが無い / 違う | 401 / 403。行は増えない。テスト済み: `federation_sites_test.cpp` |
| 失効 | 鍵が通らなくなり、接続が切れる。テスト済み: `federation_sites_test.cpp` |

## instructions.poll

| 項目 | 内容 |
|---|---|
| 目的 | 外のエージェントが、定時ジョブの指令を取りに来る。指令を足すのは定時ジョブだけで、足す口は無い |
| 口 | `GET /v1/instructions` |
| 認証と認可 | 手元の loopback はそのまま。ほかは指令の鍵 (SSO より前に答える) |
| 副作用 | 受領から 30 分結果の無い指令を、受け取り待ちへ戻す (定時ジョブの指令は、別の見回りが扱う) |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `agent` | 文字列 | 必須 | `dots`、`duet`、`muse`、`grok`、`gemini` |
| `status` | 文字列 | 任意 | `pending` (既定)、`acked`、`done`、`failed` |
| `limit` | 整数 | 任意 | 1〜20。既定 10 |

応答: 200 `{data:{instructions:[{id, type, title, body, params, createdAt}]}}`。古い順。`id` は `inst:<agent>:<UTC の時刻>:<16 進 6 桁>`。取り出しただけでは状態は変わらない。

| `error.code` | status | 条件 | 復旧 |
|---|---|---|---|
| `missing_field`、`invalid_field` | 400 | 項目が無い、値域に合わない | 直す |
| `token_required` | 401 | 鍵が無い、違う、Cc に設定が無い | 鍵を直す |
| `not_found` | 404 | 決められた口でない。method の違いも 404 | 道を直す |
| `too_large` | 413 | 64 KiB を超えた | 小さくする |
| `internal_error` | 500 | 処理の失敗 | 送り直す |

この表は `instructions.*` の全部に共通である。

| 入力・状況 | 期待結果 |
|---|---|
| ほかの機械から、鍵なし / Cc に鍵の設定が無い | どちらも 401。テスト済み: `cron_agents_test.cpp` |
| `limit=21`、`status=` (空)、知らない `agent` | 400。テスト済み: `cron_agents_test.cpp` |

## instructions.ack と instructions.result

| 項目 | 内容 |
|---|---|
| 目的 | 指令を受け取った、終わったと知らせる |
| 口 | `POST /v1/instructions/:id/ack`、`POST /v1/instructions/:id/result` |
| 認証と認可 | `instructions.poll` と同じ。`agent` が指令の宛先と違えば 404 |
| 副作用 | 指令の状態を変える。定時ジョブの結果は、後の巡回が投稿・提案・カードに反映する |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `agent` | 文字列 | 必須 | `instructions.poll` と同じ |
| `status` | 文字列 | `result` で必須 | `done`、`failed` |
| `summary` | 文字列 | `result` で必須 | 空白を除いて 1〜400 文字 |
| `detail` | オブジェクト | 任意 | JSON で 16000 バイトまで |

知らない項目は断る。`content-type` は JSON。

応答: 202 (受け付けた) か 200 (同じ内容の再送)。`ack` は `{duplicate, data:{instruction:{id, status, ackedAt}}}`、`result` は `{delivered:true, failed:false, duplicate, data:{instruction:{id, status, finishedAt}}}`。
`failed` は「届かなかった」の印で、いつも `false`。作業の成否は `data.instruction.status` に入る。

| `error.code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_body`、`unknown_field` | 400 | JSON のオブジェクトでない、知らない項目 | 直す |
| `already_finished` | 409 | `ack` の相手が、もう終わっている | 次の指令へ進む |
| `result_conflict` | 409 | 違う結果が記録済み | 送り直さない |

| 今の状態 | `ack` | `result` |
|---|---|---|
| `pending` | `acked` になる | 受領を飛ばして `done` か `failed` になる |
| `acked` | 200、最初の時刻 | 同じ |
| `done`、`failed` | 409 | 同じ内容なら 200、違えば 409 |

定時ジョブの指令は、結果が無いと合わせて 3 回まで送り直し (同じ `id`)、それでも無ければ Cc が `failed` にする。その後に届いた結果は 409 になる。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ結果の再送 / 違う結果 | 200 / 409。テスト済み: `cron_agents_test.cpp` |
| 64 KiB を超える本文 | 413。テスト済み: `cron_agents_test.cpp` |

## instructions.history と instructions.get

| 項目 | 内容 |
|---|---|
| 目的 | 指令の一覧と 1 件を、手元の画面で読む |
| 口 | `GET /v1/instructions/history`、`GET /v1/instructions/:id` |
| 認証と認可 | 手元の loopback だけ。指令の鍵があっても、公開側は 403 `local_only` |
| 副作用 | `history` は `instructions.poll` と同じ戻しをする。`get` は無し |

要求 (`history` だけ): `agent`、`status` (どちらも任意。無いか空なら全部)、`limit` (1〜100、既定 50)。並びは新しい順。

応答: `get` は 200 `{data:{instruction:{id, agent, type, title, status, createdAt, ackedAt, finishedAt, resultSummary}}}`。
`history` は 200 `{data:{instructions:[…]}}` で、同じ項目に `body`、`params`、`resultDetail` と、定時ジョブの物だけ `delivery` (`{sends, maxSends:3, lastSentAt}`) が付く。
`ackedAt`、`finishedAt`、`resultSummary`、`resultDetail` は、受領・終了の前は null。終わって 90 日を過ぎた指令は消える。

旗が切のとき、`history` は空の一覧を 200 で返し、`get` は 404 になる。エラーは `instructions.poll` の表と同じ。

| 入力・状況 | 期待結果 |
|---|---|
| 公開側から | 403 `local_only`。テスト済み: `cron_agents_test.cpp` |
| 形の違う ID、無い ID | 404。テスト済み: `cron_agents_test.cpp` |
