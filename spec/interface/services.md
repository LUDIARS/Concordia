---
type: interface
title: "サービス操作と配備の API"
service: concordia
domain: http-interface
status: implemented
related:
  - ../feature/develop-confirm-flow.md
  - ../feature/checkout-published-deploy.md
  - ../feature/service-deployed-notify.md
  - ../feature/release-published-notify.md
updated: 2026-12-25
---

# サービス操作と配備の API

一覧と共通の決まりは [README.md](README.md)。Excubitor を通したサービスの起動・停止と、配備の知らせ、死活を扱う。

## 共通

- Concordia は自分でサービスを起動しない。起動・停止・再起動は、必ず Excubitor に頼む。
- develop 版のサービスコードは `<code>-develop`。main 版と同じポートを使うので、片方を止めてからもう片方を起動する。
- `cache-control: no-store` を付ける。付けないのは死活、`services.hub`、`services.list`。
- 本文は 256 KiB まで、`events.*` は 512 KiB まで。超えると、413 でなく 400 `invalid_body` になる (`revisor.notice` だけは 413 `too_large`)。

## Excubitor へ頼む操作

`confirms.*` と `revisor.notice` が共通で使う。下の「実行する所」に `excubitor` と書いた単位は、すべてこの形で呼ぶ。

Excubitor の側の定義は、[サービスの操作の API](https://github.com/LUDIARS/Excubitor/blob/spec/api-definitions/spec/interface/service-control.md)が正本である。

| 項目 | チェーンの形 | 今の実装 |
|---|---|---|
| 運び方 | [サービス共通操作契約](https://github.com/LUDIARS/AIFormat/blob/main/protocol/service-operations.md)の `Execute` (`0x0302`)。Concordia の根の下の単位を `call` で渡す | `POST /api/v1/services/:code/control` |
| 機能 | `target.pin` は `service: excubitor`、`subject` は `service.start`、`service.restart`、`service.stop`、`version: 1.0.0` | `{"action": …}` |
| 要求 | `code` と `build`。**Concordia がもうビルドした checkout では `build: never` を渡す。** 渡さないと二度ビルドする | `action` だけ。二度ビルドする |
| 成功 | 死活の確認が 3 回続けて通った。Concordia は自分で死活を読まない | `ok: true` は「プロセスを作れた」だけ。Concordia が死活を 3 秒おきに 10 回読む |
| 死活の確認先が無いサービス | `health: "alive"` (プロセスが生きているだけ) と返る | 履歴が一度も付かなければ、成功とみなす |
| 止まっているサービスの停止 | 成功 (`unchanged`) | 502 の失敗 |
| 同じサービスの操作が動いている | `BUSY` で断られる。その終わりを待って、新しい `call` で出す | 前の終わりまで待たされる |
| 失敗 | `error.kind` と `effect`。戻すかどうかは Concordia が決める | 502 か 503 が例外になる |
| 期限 | 起動と再起動は 40 分、停止は 90 秒 | **120 秒で切る。** ビルドの上限 (30 分) より短い |
| 応答が届かない | 送り直さず、`ReadChain` か `GetStatus` で読む | 失敗として扱う |
| `unitLimit` | 1 回 7。深さは 2 | - |

`Execute` の `origin` は `flow`、`run`、`step` が必須で、人が始めた操作の書き方がまだ無い。契約の側で決まるまで、移せない。

## confirms.start

| 項目 | 内容 |
|---|---|
| 目的 | 人が、develop に入った変更を動かして確かめるために、サービスを develop 版へ切り替える |
| 口 | `POST /v1/confirm/start` |
| 版 | 1 |
| 認証と認可 | **管理**。人の操作で、AI の鍵では呼べない |
| 副作用 | develop のクローンを `origin/develop` に合わせる。main 版を止め、develop 版を起動する。確認の行を `confirming` にする |
| 旗 | `CONCORDIA_WORKFLOW_TEST_ENABLED=1`。切なら 409 `workflow_disabled`。DB が無ければ 404 |
| `waitMs` | 1000 |
| `timeoutMs` | 9000000 (150 分)。git 5 回 × 2 分、`npm ci` と `npm run build` が各 15 分、Excubitor の起動 2 回 × 40 分と停止 2 回 × 90 秒 |
| `retainMs` | 86400000。人が結果を見るまでに時間があく |
| `durable` | `true` |
| `cancel` | `cooperative`。`switch` に入る前だけ。入った後は、戻す所まで進める |
| 同時に進める数 | 確認の操作は全体で 1。動いていれば、待たせずに `CHAIN_BUSY`。今は 8 件まで待たせ、溢れたら 503 `busy` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `service` | 文字列 | 必須 | 1〜64 文字。main 版のサービスコード |
| `session_id` | 文字列 | 任意 | 120 文字まで。記録にだけ使う |
| `reason` | 文字列 | 任意 | 500 文字まで。`ng` だけが使う |

承認した人は、要求の証明 (管理トークンか SSO) から決める。

### チェーンの形

```text
confirm-start
├─ select                         確認待ちの行とクローンを決める
├─ sync         after select      develop のクローンを合わせる
├─ build        after sync        ビルドする
└─ switch       after build       版を切り替える
   ├─ to-develop                  main 版を止めて develop 版を起動する
   │  ├─ stop-main                Excubitor に頼む
   │  └─ start-develop  after stop-main   Excubitor に頼む (死活の確認まで)
   └─ restore-main                to-develop が失敗したときだけ、実行中に足す
      ├─ stop-develop             Excubitor に頼む
      └─ start-main     after stop-develop   Excubitor に頼む
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `select` | - | 必須 | `runs:Id[], repo:文字列` | `no-pending-run`、`develop-clone-missing` (再試行不可) | 自分 | 上限 5 秒 |
| `sync` | `select` | 必須 | `developSha:文字列` | `clone-dirty` (不可)、`git-failed` (可) | git | 上限 10 分 (2 分 × 5) |
| `build` | `sync` | 必須 | `ran:真偽` | `build-failed` (可) | npm | 上限 30 分 |
| `switch` | `build` | 必須 | `version:"develop" または "main"` | `develop-not-started` (可) | 自分 | 子の合計 |
| `to-develop` | - | 任意 | なし。子が持つ | `child-failed` | 自分 | 上限 42 分 |
| `stop-main`、`start-develop` | -、`stop-main` | 必須 | Excubitor の結果 | Excubitor の宣言 | `excubitor` | 上限は停止 90 秒、起動 40 分 |
| `restore-main` | - | 必須 | なし。子が持つ | `child-failed` | 自分 | 上限 42 分 |
| `stop-develop`、`start-main` | -、`stop-develop` | 必須 | Excubitor の結果 | Excubitor の宣言 | `excubitor` | 上限は停止 90 秒、起動 40 分 |

- 深さは自分の分が 4。Excubitor の分 (2) を足して 6。単位の数は最大 35 (自分 7、呼び出し 4 × 7)。
- `to-develop` が失敗したら `restore-main` を足し、戻し終わってから `switch` を `failed` にする。戻せなければ `effect` は `partial`。
- **Excubitor の応答が不明でも `restore-main` を足す。** 先に `ReadChain` で `stop-main` と `start-develop` の終わりを確かめ、
  確かめられなければ戻さずに `effect` を `unknown` とし、管制カードで人に渡す。
- 途中の結果は表示にだけ使う。`switch` が終わるまで、develop 版で確かめ始めない。

### 応答とエラー

今の応答は、成功が 200、できなかったときが 409 で、どちらも同じ形。

| 項目 | 型 | 内容 |
|---|---|---|
| `ok` | 真偽 | できたか |
| `message` | 文字列 | 人が読む文 |
| `runs` | 配列 | 対象の行。項目は [`confirms.list`](#confirmslist) |

チェーンの `data` は `runs` と `version`。`message` は画面で組み立てる。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `workflow_disabled` | 409 | 旗が切 | 設定で入れる |
| (`ok: false`) | 409 | 確認待ちが無い、クローンが無い、同期・ビルド・起動の失敗 | `message` と行の `error` を読む |
| `internal_error` | 500 | 自分の失敗。結果は不明 | `confirms.list` で行の状態を見て、`services.list` で今の版を確かめる |
| `handler_timeout` | 503 | 30 秒を過ぎた。仕事は続く | `confirms.list` で行の状態を見る |

### 状態と受け入れケース

| 行の状態 | 操作 | 処理 | 遷移先 | 再実行 |
|---|---|---|---|---|
| `pending`、`failed` | `start` | 上のとおり | 成功は `confirming`、ビルドの失敗は `pending`、ほかの失敗は `failed` | 可 |
| `confirming` | `start` | もう一度合わせてビルドし、切り替える | 同じ | 可。同じ作業をもう一度する |
| `confirming` | `ok` | main へ反映し、main 版を起動 | 成功は `confirmed`、失敗は `failed` | 反映の後の失敗は、送り直すと「確認中の変更がありません」になる |
| `confirming` | `ng` | main 版へ戻す | `pending` | 可 |
| `confirmed` | 全部 | 無し | 変更なし | 不要 |

| 入力・状況 | 期待結果 |
|---|---|
| ビルドの要らないリポで、1 秒以内に起動する | `succeeded` の応答一つ |
| ビルドに 10 分かかる | 1 秒で `pending`。`select` の結果が入る。残りは push |
| develop 版が起動しない | `restore-main` の後に `switch` と根が `failed`。main 版が動いている。今の版はテスト済み: `release_confirm_test.cpp` |
| Excubitor が 120 秒を過ぎても答えない | `pending` のまま待つ。終わりを `ReadChain` で確かめてから、戻すかを決める |
| Excubitor が別の操作中で断る | `stop-main` が `failed` (`BUSY`)。main 版は動いたままなので、`restore-main` は何も変えずに終わる |
| 途中で Concordia が再起動する | 続きを `ReadChain` で確かめてから進めるか、`interrupted` で終える |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | `POST /v1/confirm/start`。終わるまで答えず、30 秒で 503。仕事は続く |
| 今の相手 | `concordia-cli` (120 秒待つが、先に 503 が返る)、Discord の `/confirm` (HTTP を通らない) |
| 変わること | 1 秒で `pending` が返り、単位ごとの進みが見える。503 が「断られた」に見えなくなる |
| 並べて動かす間 | CLI と Discord を新しい口へ移すまで残し、呼び出しが 14 日間無ければ消す |

## confirms.ok

| 項目 | 内容 |
|---|---|
| 目的 | 確かめ終えた develop を main に反映し、main 版で起動し直す |
| 口 | `POST /v1/confirm/ok`。要求、旗、認証は [`confirms.start`](#confirmsstart) と同じ |
| 副作用 | GitHub の main を進める (fast-forward だけ)。develop 版を止め、main 版を起動する。Actio の確認タスクを `done` にする |
| 承認 | 既定では、始めた人がそのまま OK を出せる。`CONCORDIA_CONFIRM_SEPARATE_APPROVER=1` なら、始めた人とは別の人に限り、同じなら 409。だれが始め、だれが OK を出したかは、どちらの形でも証明から決めて残す |
| `timeoutMs` | 5400000 (90 分)。git 11 回 × 2 分、Excubitor の停止 90 秒と起動 40 分、Actio の更新 |
| `retainMs` / `durable` / `cancel` | 86400000 / `true` / `none` |

```text
confirm-ok
├─ select                          確認中の行と、承認した人、SHA を確かめる
├─ promote       after select      確かめた SHA を main へ反映する
├─ sync-main     after promote     main のクローンを合わせる (任意)
├─ to-main       after sync-main   develop 版を止めて main 版を起動する
│  ├─ stop-develop                 Excubitor に頼む
│  └─ start-main  after stop-develop   Excubitor に頼む
└─ complete-task × 行の数 (上限 64、並列)  after to-main   Actio の確認タスクを終える
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `select` | - | 必須 | `runs:Id[], developSha` | `no-confirming-run`、`same-approver` (分ける設定のときだけ)、`sha-ambiguous` (不可) | 自分 | 上限 5 秒 |
| `promote` | `select` | 必須 | `mainSha` | `develop-moved`、`not-fast-forward` (不可)、`git-failed` (可) | git、GitHub | 上限 12 分 |
| `sync-main` | `promote` | 任意 | `synced:真偽` | `clone-dirty`、`other-branch`、`git-failed` | git | 上限 10 分 |
| `to-main` | `sync-main` | 必須 | なし。子が持つ | `child-failed`。`effect` は `partial` (main への反映は残る) | 自分 | 上限 42 分 |
| `complete-task`。`key` は行の ID | `to-main` | 任意 | なし | `actio-unavailable` (可) | `actio` | 上限 30 秒 |

- 深さは自分の分が 3。単位の数は最大 83 (自分 5、呼び出し 2 × 7、タスク 64)。64 を超える行は、一つの単位にまとめて件数を返す。
- `promote` の push の応答が不明なら、`origin/main` を読んで確かめる。もう一度 push しない。
- `complete-task` が失敗しても、残りの行の確認は終える。閉じられなかったタスクを `message` に入れる。

応答とエラーは `confirms.start` と同じ形。

| 入力・状況 | 期待結果 |
|---|---|
| 始めた人と同じ人が OK を出す | 既定では `succeeded`。分ける設定なら `failed` (`same-approver`、今の口は 409)。テスト済み: `release_confirm_test.cpp` |
| 確認の間に develop が進んだ | `failed` (`develop-moved`)。main は変わらない |
| main 版の起動が失敗する | `failed`、`effect` は `partial`。`promote` の結果が残る |
| 終わるまでに 20 分かかる | 1 秒で `pending`、残りは push |

切り替えは `confirms.start` と同じ。

## confirms.ng

確認をやめて main 版へ戻す。口は `POST /v1/confirm/ng`。要求、旗、認証は [`confirms.start`](#confirmsstart) と同じ。
副作用は、develop 版の停止、main 版の起動、行を `pending` に戻すこと。`timeoutMs` は 3000000 (50 分。停止 90 秒と起動 40 分)、`durable` は `true`、`cancel` は `none`。

```text
confirm-ng
├─ select                          確認中の行を決める
└─ to-main       after select      develop 版を止めて main 版を起動する
   ├─ stop-develop                 Excubitor に頼む
   └─ start-main  after stop-develop   Excubitor に頼む
```

- どの単位も必須。`select` は `runs:Id[]` を返し、確認中の行が無ければ `no-confirming-run`。深さは自分の分が 2、単位の数は最大 17。
- main 版の起動に失敗したら、今の口は 409 で、行は `confirming` のまま残る。もう一度 `confirms.ng` を送れば続きから戻せる。チェーンでは `start-main` と根が `failed` になる。

| 入力・状況 | 期待結果 |
|---|---|
| 確認中の行がある | main 版が動き、行は `pending`。`error` に理由が残る。テスト済み: `release_confirm_test.cpp` |
| main 版が起動しない | 根が `failed`。行は `confirming` のまま |
| 1 秒で終わらない | `pending`、残りは push |

## confirms.list

| 項目 | 内容 |
|---|---|
| 目的 | 人の確認を待っている変更を見る |
| 口 | `GET /v1/confirm` |
| 認証と認可 | **入口** |
| 旗 | 切でも読める |

応答は `confirms` の配列。終わっていない行 (`pending`、`confirming`、`failed`) だけが入る。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`repo_origin`、`repo_name`、`pr_title` | 文字列 | |
| `pr_number` | 整数 | |
| `status` | 文字列 | `pending`、`confirming`、`confirmed`、`rejected`、`failed` |
| `service_code` | 文字列か null | null は、起動を伴わないリポ |
| `pr_url`、`develop_sha`、`start_approved_by`、`promotion_approved_by`、`error`、`actio_task_ref` | 文字列か null | まだ無ければ null |
| `memoria_task_id` | 整数か null | 前の版の行だけ |
| `created_at`、`updated_at` | 整数 | ms |

読取だけで、状態は変わらない。DB が読めなければ 500 `internal_error`。

| 入力・状況 | 期待結果 |
|---|---|
| 確認待ちが 2 件 | 2 件を返す。テスト済み: `release_confirm_test.cpp` |
| 旗が切 | 200。読む口は開いたまま。テスト済み: 同じ |

## testing.claim と testing.release

| 項目 | 内容 |
|---|---|
| 目的 | あるサービスで動作確認をしていると知らせる。錠ではなく一報で、ぶつかっても通す |
| 口 | `POST /v1/testing/claim`、`POST /v1/testing/release` |
| 認証と認可 | **入口** |
| 副作用 | 宣言の行を足す、または閉じる。ぶつかったら Discord の管制チャンネルへ 1 通出す |
| 旗 | `confirms.start` と同じ |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `session_id` | 文字列 | 必須 | 1 文字以上。宣言する側の名前 |
| `service` | 文字列 | `claim` は必須 | 1〜64 文字。`release` で省くと、その名前の宣言を全部閉じる |
| `branch` | 文字列か null | 任意 | 200 文字まで。`claim` だけ |
| `note` | 文字列 | 任意 | 500 文字まで。文字化け (U+FFFD) があれば断る。`claim` だけ |

`claim` の応答は `ok: true`、`claim` (宣言)、`conflicts` (同じサービスの、ほかの名前の宣言)。`release` は `ok: true` と `released` (閉じた数)。
宣言の項目は [`testing.list`](#testinglist)。

宣言は 1 時間で無効になる。同じ名前と同じサービスで送り直すと、前の宣言を閉じて新しく作るので、送り直してよい。`release` も送り直してよい (0 件になるだけ)。

| 入力・状況 | 期待結果 |
|---|---|
| ほかの名前が宣言中 | 200。`conflicts` に 1 件。錠にはならない |
| `note` に U+FFFD | 400 `invalid_body`。送り方の説明が `detail` に入る |
| 知らない名前の `release` | 200、`released` は 0 |

## testing.list

`GET /v1/testing`。**入口**。応答は `claims` の配列で、1 時間以内の、閉じていない宣言だけが入る。

| 項目 | 型 | 内容 |
|---|---|---|
| `id`、`started_at` | 整数 | `started_at` は秒 |
| `service`、`session_id`、`note` | 文字列 | |
| `branch`、`released_at` | 文字列か null、整数か null | `released_at` はいつも null |

| 入力・状況 | 期待結果 |
|---|---|
| 1 時間前の宣言 | 出ない |
| 表が読めない | 500 `internal_error` |

## checkouts.lock

| 項目 | 内容 |
|---|---|
| 目的 | Revisor が、手元のクローンを進めてよいかを聞く |
| 口 | `GET /v1/checkouts/lock?repo_path=&branch=&repo_origin=` |
| 認証と認可 | **入口** |

`repo_path`、`branch`、`repo_origin` は、どれも空でない文字列で必須。`repo_origin` は `owner/repo` に直せる形で、資格を含まないこと。

応答は、進めてよければ `{"allowed": true}`。だめなら `allowed: false`、`reason`、`holders`。

- C++ 版はセッションを持たないので、`reason` は `testing_claim_active` だけになる (`session_active` と `branch_in_use` は出ない)。
- `holders` の項目は `kind` (`testing_claim`)、`session_id`、`service`、`note`、`since` (秒)、`branch` (無ければ null)。`task` と `repo_path` はいつも null。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_query` | 400 | `repo_path` か `branch` が無い | 直す |
| `invalid_repo_origin` | 400 | `reason` は `empty`、`credentials_present`、`not_canonical` | 直す。原文は返さない |
| `claims_unavailable` | 503 | 宣言の表が無い | 進めない |
| `internal_error` | 500 | 読めない | 進めない |

どの error にも `allowed: false` が付く。呼び手は、200 で `allowed: true` のときだけ進める。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ名前のサービスが宣言中 | `allowed: false`。テスト済み: `checkouts_test.cpp` |
| 表が無い | 503、`allowed: false`。テスト済み: 同じ |

## revisor.notice

| 項目 | 内容 |
|---|---|
| 目的 | Revisor が、審査の終わり、マージ、クローンの前進を知らせる。前進の知らせで、本体クローンをビルドして再起動する |
| 口 | `POST /v1/revisor/notices` |
| 版 | 1 |
| 認証と認可 | 見出し `x-hub-token` が、Hub の設定の `revisor` の鍵と一致すること。鍵が未設定なら、いつも 401 |
| 副作用 | Gen5 の記録、マージの巡回の前倒し。`CONCORDIA_CHECKOUT_DEPLOY=1` なら、ビルドと再起動 |
| 使う相手 | `revisor`。Node 版の Revisor は、この口へ送っていない (前の版の口へ送る)。C++ 版は、鍵を入れると審査とマージの結果を送る |
| `timeoutMs` | 5400000 (90 分)。ビルド 30 分、Excubitor の再起動 40 分、前後の処理 |
| `retainMs` / `durable` / `cancel` | 86400000 / `true` / `none` |
| 同時に進める数 | サービスごとに 1。動いていれば `CHAIN_BUSY` で断り、Revisor が送り直す。今は全体で 1、待ちは 8 |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `text` | 文字列 | 必須 | 空白だけでない 64 KiB まで |
| `ts` | 数 | 任意 | 0 より大きく 1e15 以下 (ms)。省くと受けた時刻 |
| `event` | 文字列 | 任意 | `merged`、`bypass_merged` (審査を通さないマージ)、`failed`、`action_required`。知らない値なら `text` で読む |
| `repository` | 文字列 | `event` があれば必須 | 空白と `#` を含まない ASCII、200 文字まで |
| `prNumber` | 整数 | `event` があれば必須 | 1 以上 |

`event` があれば、文に依らずに項目で見分ける。無ければ、`text` の 1 行目から種類、リポジトリ、PR の番号を拾う。
`merged` と `bypass_merged` は、どちらもマージの知らせとして扱う。Gen5 の記録では、審査を通していないことを分けて残す。
クローンの前進は、今も `text` からリポジトリ、PR の番号、SHA を拾う。刷新では、前進の知らせも種類と `sha` を別々の項目にする。

### チェーンの形

```text
revisor-notice
├─ record                          記録し、Gen5 とマージの巡回へ渡す
└─ checkout-deploy                 クローンの前進のときだけ足す (任意)
   ├─ resolve                      サービスと本体クローンを決める
   ├─ claim        after resolve   試験の宣言を取る
   ├─ build        after claim     ビルドする
   ├─ restart      after build     Excubitor に頼む
   └─ report       after restart   Discord へ 1 行出す (任意)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `record` | - | 必須 | `duplicate:真偽` | なし | 自分 | 上限 5 秒 |
| `checkout-deploy` | - | 任意 | `outcome:"deployed" または "skipped", reason?` | `child-failed` | 自分 | 子の合計 |
| `resolve` | - | 必須 | `service?, reason?` (`no-repository`、`no-service`、`no-main-clone`) | なし。見送りは失敗にしない | `excubitor` の一覧 (60 秒覚える) | 上限 2 分 |
| `claim` | `resolve` | 必須 | `held:真偽` | なし。人が確認中なら見送る | 自分 | 上限 5 秒 |
| `build` | `claim` | 必須 | `ran:真偽` | `build-failed` (可) | npm | 上限 30 分 |
| `restart` | `build` | 必須 | Excubitor の結果 | Excubitor の宣言 | `excubitor` | 上限 40 分 |
| `report` | `restart` | 任意 | なし | `discord-failed` | `discord` | 上限 45 秒 |

- 見送るときは、その後の単位を作らない。`build` と `restart` は、`claim` が取れてから足す。
- 宣言は、`checkout-deploy` が終端になる前に必ず外す。
- 深さは自分の分が 3。単位の数は最大 14 (自分 7、Excubitor 7)。
- `build` が失敗しても、マージとクローンの前進は戻さない。動いているサービスは前の版のまま。

### 応答とエラー

今の応答は 202。`accepted: true` と `checkout_published` (前進の知らせなら `repository`、`sha`、`pr_number`。読めない項目は null。前進でなければ全体が null)。
**ビルドと再起動の結果は、送った側へ返らない。** 待ちが 8 件を超えると、記録だけを残して捨てる。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `too_large` | 413 | 本文が 256 KiB 超 | 短くする |
| `unauthorized` | 401 | 鍵が無い、合わない、未設定 | 鍵を入れる |
| `invalid_body` | 400 | `text` が無い、長い、`ts` の値域、`event` と一緒の項目の形 | 直す |

### 状態と受け入れケース

同じリポジトリと SHA (無ければ PR の番号) の知らせは、10 分の間 1 回だけ動く。待ちは DB に置き、再起動の後も続ける。
途中で止まった配備はやり直さず、結果が分からないと人へ知らせる。

| 入力・状況 | 期待結果 |
|---|---|
| ビルドの要らないサービスの前進 | 1 秒で `pending` か、終われば `succeeded` |
| 同じ前進を 2 回 | 2 回目は動かない。テスト済み: `checkout_deploy_test.cpp` |
| 人が確認中のサービス | `checkout-deploy` は `succeeded`、`outcome` は `skipped`。サービスは止まらない。テスト済み: 同じ |
| `restart` が失敗する | `checkout-deploy` は `failed`、根は `succeeded` (知らせは受け取った)。`trace` で分かる |
| 鍵が合わない | 401。中身を読まない。テスト済み: `revisor_write_test.cpp` |
| 審査を通さないマージの知らせ | マージの巡回を前倒しする。文でも項目でも同じ。テスト済み: 同じ |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | `POST /v1/revisor/notices`。202 だけ |
| 今の相手 | C++ 版の Revisor (`text` と `ts` だけを送る) |
| 変わること | 結果が push で返る。文の解釈をやめる |
| 並べて動かす間 | Revisor が新しい口へ移り、呼び出しが 14 日間無ければ消す |

## events.service-deployed

| 項目 | 内容 |
|---|---|
| 目的 | Excubitor が、サービスの新しい版が動き始めたことを知らせる。宛先のチャンネルへ配る |
| 口 | `POST /v1/events/service-deployed` |
| 版 | 1 |
| 認証と認可 | 見出し `x-excubitor-token` の一致。Concordia に鍵が無ければ、公開側でない loopback を通す |
| 副作用 | 台帳に (サービス, 版) を書き、Discord、Slack へ送る。直ったバグ報告を閉じる |
| 旗 | `CONCORDIA_DEPLOY_NOTICES=1`。切なら 503 `deploy_notices_disabled` |
| 使う相手 | `excubitor`。10 秒待ち、失敗しても送り直さない |
| `timeoutMs` | 60000 |
| `retainMs` / `durable` / `cancel` | 86400000 / `true` / `none` |

### 要求

知らない項目があれば断る。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `code` | 文字列 | 必須 | 1〜32 文字 |
| `previousHash`、`currentHash` | 文字列 | 必須 | 7〜128 文字 |
| `version` | 文字列 | 必須 | 1〜128 文字 |
| `startedAt` | 文字列 | 必須 | UTC の ISO 8601 (`Z`) |
| `restartCount` | 整数 | 必須 | 0 以上 |

### チェーンの形

```text
service-deployed
├─ claim                             同じ版を 1 回だけにする
├─ changes       after claim         差分を Revisor に聞く (任意)
└─ deliver       after changes       宛先へ配る
   └─ deliver-target × 宛先の数 (上限 40、並列)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `claim` | - | 必須 | `duplicate:真偽` | なし | 自分 | 上限 5 秒 |
| `changes` | `claim` | 任意 | `pullRequests:整数` | `revisor-unavailable` (可) | `revisor` の変更の一覧 | 上限 10 秒 |
| `deliver` | `changes` | 必須 | `delivered:整数, failed:整数` | なし | 自分 | 上限 40 秒 |
| `deliver-target`。`key` は宛先 | - | 任意 | なし | `target-failed` (可) | `discord`、`slack` | 上限 20 秒 |

深さは 3、単位の数は最大 44。`duplicate` なら、残りの単位を作らずに `succeeded` で終える。1 つの宛先の失敗で、ほかを止めない。

### 応答とエラー

今の応答は 202 (同じ版の 2 回目は 200)。`duplicate`、`delivered`、`failed` (配列。`{target: {kind, target, subsidiaryId?}, error?}`)、`fallback` (差分が取れず「反映のみ」で配ったか)。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `deploy_notices_disabled` | 503 | 旗が切 | 旗を入れる |
| `unauthorized` | 401 | 鍵が合わない | 鍵を直す |
| `invalid_body` | 400 | 要求の表に合わない。`detail` は無い | 直す |

### 状態と受け入れケース

宛先ごとに、届いたかを台帳に持つ。同じ版をもう一度受けたら、届いていない宛先だけに出す。全部に届いていれば `duplicate` になる。

| 入力・状況 | 期待結果 |
|---|---|
| 宛先が 1 つで、1 秒以内 | `succeeded` の応答一つ |
| Revisor が 10 秒答えない | `pending`。`changes` は `timed_out`、「反映のみ」で配る |
| 3 つの宛先のうち 1 つが失敗 | 根は `succeeded`。失敗した行が残る。今の版はテスト済み: `deploy_notices_test.cpp` |
| 同じ版を 2 回 | 2 回目は配らない。テスト済み: 同じ |

### 切り替え

今の口は、宛先へ順に送り終えてから答える。Revisor に 10 秒、宛先ごとに最長 15〜20 秒かかるので、Excubitor の 10 秒を超えうる。
そのとき Excubitor は失敗と記録するが、知らせは届いている。新しい口は 1 秒で `pending` を返す。Excubitor が移ってから 14 日間呼び出しが無ければ、今の口を消す。

## events.release-published

| 項目 | 内容 |
|---|---|
| 目的 | Revisor が、リリースを公開したことを知らせる。宛先へ配る |
| 口 | `POST /v1/events/release-published`。旗、認証、期限、`retainMs`、`durable` は [`events.service-deployed`](#eventsservice-deployed) と同じ |
| 副作用 | 台帳に (リポジトリ, タグ) を書き、Discord、Slack へ送る |
| 使う相手 | `revisor`。3 秒待つ |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repository` | 文字列 | 必須 | 1〜512 文字 |
| `kind` | 文字列 | 必須 | `major`、`minor` |
| `tag`、`version` | 文字列 | 必須 | 1〜128 文字 |
| `previousTag` | 文字列か null | 任意 | 1〜128 文字 |
| `title` | 文字列 | 必須 | 1〜512 文字 |
| `notice` | 文字列 | 必須 | 20000 文字まで |
| `releaseUrl` | 文字列 | 必須 | 2048 文字までの URL |
| `publishedAt` | 文字列 | 必須 | UTC の ISO 8601 |

木は `events.service-deployed` から `changes` を除いた形 (`claim` → `deliver` → 宛先ごとを並列)。深さは 3、単位の数は最大 43。
今の応答は `duplicate`、`unconfigured` (宛先が 1 つも無い)、`delivered`、`failed`。202、2 回目は 200。エラー、台帳の扱い、切り替えも同じ。

| 入力・状況 | 期待結果 |
|---|---|
| 宛先が無い | `unconfigured: true`。台帳には残る。テスト済み: `deploy_notices_test.cpp` |
| 同じタグを 2 回 | 2 回目は配らない。テスト済み: 同じ |
| 3 秒で配り終わらない | `pending`、残りは push |
| 1 つの宛先が失敗 | 根は `succeeded`。失敗した行が残る |

## events.package-updates

| 項目 | 内容 |
|---|---|
| 目的 | Excubitor の見回り (ergo-watch) が見つけたパッケージの更新を、デプロイ通知のチャンネルへ出す |
| 口 | `POST /v1/events/package-updates`。旗と認証は [`events.service-deployed`](#eventsservice-deployed) と同じ |
| 副作用 | 台帳に (`runId`, 番号) を書き、Discord へ順に送る。メンションの並びは崩す |
| 使う相手 | `excubitor`。10 秒待つ |
| `timeoutMs` | 480000。20 通 × 20 秒に、待ちの分を足した |
| `retainMs` / `durable` / `cancel` | 86400000 / `true` / `none` |

要求は `source` (`ergo-watch` だけ)、`runId` (1〜128 文字)、`messages` (1〜20 件。`text` は 1〜1900 文字、`private` は真偽)。どれも必須で、知らない項目は断る。

木は根の下に `post` × 通の数 (上限 20)。順を守るので、`after` で一つ前の `post` を待つ。`key` は番号、必須かどうかは任意。
深さは 2、単位の数は最大 21。失敗の理由は `discord-failed` (可)。

今の応答は 202 で、`delivered` (数)、`failed` (`{index, error}`)、`duplicate` (全部が送り済み)。チャンネルが未設定なら 503 `not_configured`。

**失敗した番号は台帳から外すので、同じ `runId` で送り直すと、失敗した分だけが出る。** ほかの 2 つの知らせと違う。

| 入力・状況 | 期待結果 |
|---|---|
| 3 通のうち 2 通目が失敗し、送り直す | 2 通目だけが出る。テスト済み: `deploy_notices_test.cpp` |
| 20 通で 10 秒を超える | 今は Excubitor が時間切れにする。チェーンでは `pending` |
| 全部が送り済み | `duplicate: true` |

## services.list

`GET /v1/service-status`。**閲覧**。組織モードだけにあり、ソロでは 404。Excubitor の拠点の一覧から作った、サービスの稼働の表。

応答は `sites` (`id`、`name`、`self`、`connected`、`stale`)、`services` と `running` (どちらも `siteId`、`code`、`name`、`state`、`checkedAt`)。
`checkedAt` は無ければ null。`project` と `repository` は、見せないために、いつも null。

DB か設定が無ければ 503 `org_registry_unavailable`、Excubitor が読めなければ 503 `service_status_unavailable`。Excubitor を待つのは 8 秒まで。

| 入力・状況 | 期待結果 |
|---|---|
| ソロ | 404 `not_found` |
| 拠点が一つ切れている | その拠点は `connected: false`。ほかは読める |

## services.subsidiary

子会社に見せるサービスを選ぶ。道は `/v1/service-status/subsidiaries/:id/` の下。読むのは **閲覧**、書くのは **管理** で、`services.list` と同じ条件が付く。

| 口 | 要求 | 応答 |
|---|---|---|
| `GET …/settings` | なし | `selection: {sites:文字列[], services:文字列[]}` |
| `PUT …/settings` | `sites` (200 件、各 120 文字まで)、`services` (1000 件、各 1500 文字まで)。両方とも必須で、ほかの項目は断る | 保存した `selection` |
| `GET …/candidates` | `site` (何度でも)、`selection=explicit` (保存した選び方を使わない) | `sites: {id, name}[]`、`services: {key, siteId, siteName, code, name}[]` |
| `GET …/status` | なし | `services.list` と同じ形で、選んだ物だけ |

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `subsidiary_not_found` | 404 | 子会社が無い | 一覧を読み直す |
| `invalid_status_selection` | 400 | 形が違う、または今の一覧に無い拠点かサービス | `candidates` を読み直す |
| `org_write_disabled` | 503 | 書く旗が切 | 旗を入れる |

`PUT` は全体を置き換えるので、送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| 無いサービスを選ぶ | 400。前の選び方のまま |
| 何も選んでいない | `status` は空 |

## services.versions

| 項目 | 内容 |
|---|---|
| 目的 | サービスの版と、動いている版のずれを Revisor に聞く |
| 口 | `GET /v1/service-versions?service=&cwd=` |
| 認証と認可 | **入口** |
| 外の応答待ち | Revisor に 15 秒まで。`cwd` を使うと git を 3 回 (各 5 秒) |

`service` は何度でも、カンマ区切りでも書ける。無ければ `cwd` (絶対パス) のリポジトリから決める。どちらかは必須。

応答は `scope` (`explicit`、`current_project`)、`requested` (文字列の配列)、`versions`。`versions` の各行は Revisor の答えの写しで、
`requested` と `services` (`service`、`name`、`repository`、`port`、`version`、`running`、`drift`) を持つ。Revisor が返さなかった値は null。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `service_or_cwd_required` | 400 | どちらも無い | 足す |
| `project_not_registered`、`invalid_cwd` | 400 | `cwd` から決められない | `service` で送る |
| `revisor_unavailable` | 503 | 登録簿が無い | |
| `revisor_request_failed` | 502 | Revisor の失敗。`detail` に文 | 時間を置く |

`cwd` の `detail` には、手元のパスを含まない決まった語だけが入る。

| 入力・状況 | 期待結果 |
|---|---|
| `service=concordia` | `scope` は `explicit`。テスト済み: `checkouts_test.cpp` |
| 引数なし | 400。全部のサービスへ広げない。テスト済み: 同じ |

## services.hub

`GET /v1/hub/services`。**入口**。各サービスの用件の表。応答は `intervalMs` と `services`。

| 項目 | 型 | 内容 |
|---|---|---|
| `code`、`name` | 文字列 | サービスの名前 |
| `display` | 文字列 | `ok`、`degraded`、`blocked`、`unknown`、`unreachable`、`stale` |
| `lastReadAt` | 文字列か null | まだ読めていなければ null |
| `reason` | 文字列 | 届かない・古いときだけ |
| `observedAt`、`summary`、`metrics`、`version`、`revision`、`ui` | | 届いて新しいときだけ |
| `attention` | 配列 | 開いている用件。持ち主の付いた物は、見てよい人にだけ |

| 入力・状況 | 期待結果 |
|---|---|
| 届かないサービス | 値を出さず `reason` を出す。開いた用件は残る。テスト済み: `hub_board_test.cpp` |
| 名乗らない相手 | 持ち主の付いた用件は出ない |

## services.hub-notify

`POST /v1/hub/notify`。サービスが「読み直して」と合図する。合図の中身は使わず、読み直すきっかけにだけする。

- 認証: 見出し `x-hub-token` が、そのサービスの鍵と一致すること。サービスが無いときも 401 で、あるかどうかを明かさない。
- 要求: `service` (文字列、必須)。本文は 1 KiB、深さ 4 まで。
- 応答: 202 `{"accepted": true}`。読み直しは後で行い、終わりは返さない。送り直してよい。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `too_large` | 413 | 1 KiB 超 | |
| `unauthorized` | 401 | 鍵が合わない、知らないサービス | |
| `throttled` | 429 | 合図が続きすぎ | 間を空ける。決まった間隔でも読み直す |

| 入力・状況 | 期待結果 |
|---|---|
| 鍵が合う | 202。テスト済み: `routes_test.cpp` |
| すぐ続けてもう一度 | 429。テスト済み: `notify_throttle_test.cpp` |

## services.health

**入口**。DB も外も見ない。

| 口 | 応答 |
|---|---|
| `GET /api/health`、`GET /health` | `ok: true`、`service: "concordia"`、`version` |
| `GET /v1/health` | 上に加えて `runtime: "native"`、`mode` (`solo`、`org`)、`hubServices` (数) |

`version` は、起動のときに `EXCUBITOR_SERVICE_VERSION` で渡された値。無ければ `unknown`。
公開ホストを使っていると、公開側からは SSO を通らないと読めない。

| 入力・状況 | 期待結果 |
|---|---|
| 版を渡さずに起動 | `version` は `unknown` |
| `POST` | 405 |

## projects.gen5

`GET /v1/gen5/projects/:code/status`。**入口**。Gen5 の 8 つの工程の進み具合を、Conflux、Excubitor (5 秒まで)、Actio から集める。

応答は `project_code`、`generated_at`、`current_step` (無ければ null)、`cycle` (`number`、`started_at`。無ければ null)、
`steps` (`id`、`name`、`owner`、`signals`、`last_event`、`state`、`stalled_after_minutes`)、`services` (`items`、`error`)、`actio` (`tasks`、`truncated`、`error`)、`signals_error`。

元の一つが読めなくても 200 で答え、その部分の `error` に `{code, message}` を入れる。

| `code` | status | 条件 | 復旧 |
|---|---|---|---|
| `project_not_registered` | 404 | 登録が無い | |
| `gen5_unavailable` | 503 | 組み込んでいない | |
| `gen5_status_unreadable` | 500 | 自分の失敗 | 時間を置く |

| 入力・状況 | 期待結果 |
|---|---|
| Excubitor が止まっている | 200。`services.error` に理由。テスト済み: `gen5_status_test.cpp` |
| 登録の無いコード | 404 |
