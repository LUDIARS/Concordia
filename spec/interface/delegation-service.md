---
title: ほかのサービスからの委託
type: interface
id: CC-IF-DELEGATION-SERVICE
service: concordia
domain: service-delegation
status: draft
---

# ほかのサービスからの委託

ほかのサービスが、AI の作業者にさせる仕事を Concordia に頼む操作を定める。C++ 版 (`native/`) だけにある。
サービス間の通信 (AIFormat `protocol/service-transport.md`) で受け、`CONCORDIA_SERVICE_LINK_DELEGATION=1` の時だけ開く。
画面、CLI、MCP の委託の口は、これとは別にある。

- **頼む操作と、終わりを待つ操作を分ける。** 委託は何日も残る。どちらが再起動しても、委託の番号で待ち直せる。
- **持ち主が画面で承認するまで、作業者は動かない。** 頼まれるたびに、承認を待つ提案が 1 件できる。だれに任せるかと、行う工程も、持ち主が承認の時に選ぶ。
- **同じ `requestKey` は、何度送っても委託が一つ。** 応答を失ったら、同じ要求をそのまま送り直す。
- 見えるのは、自分のサービスが頼んだ委託だけ。

## 番号

`contractVersion` は 1。資格は Cernere の `ServiceSession` の物 (宛先 `concordia`)。`subjectAuth` は付けない (付けたら断る。利用者の証明の形が決まるまで)。
だれが頼んだかを持ち主に見せたいときは、`body` に書く。

呼ぶサービスは、Cernere の登録に次の権限が要る。無ければ `CONCORDIA_FORBIDDEN`。同じ PC からだけ受ける。

| 権限 | 使える操作 |
|---|---|
| `delegation:write` | `delegation.submit`、`delegation.withdraw` |
| `delegation:read` | `delegation.watch`、`delegation.read` |

| 番号 | `operation` | 種類 | 副作用 | `waitMs` |
|---|---|---|---|---|
| `0x0c01` | `delegation.submit` | 単発 | あり。`requestKey` で一度だけ | 1000 |
| `0x0c02` | `delegation.watch` | チェーン | なし | 1000 |
| `0x0c03` | `delegation.read` | 単発 | なし | 1000 |
| `0x0c04` | `delegation.withdraw` | 単発 | あり。何度送っても同じ | 1000 |

## `0x0c01` `delegation.submit`

| 要求 | 型 | 必須 | 値域 |
|---|---|---|---|
| `requestKey` | 文字列 | 必須 | 1〜200 字。制御文字は不可。呼ぶ側のサービスの中で一意 |
| `project` | 文字列 | 必須 | 1〜100 字。Concordia に登録したプロジェクトの code か名前 |
| `title` | 文字列 | 必須 | 1〜400 字。承認のカードの見出しになる |
| `body` | 文字列 | 必須 | 1〜7000 字 (UTF-16 で数える)。作業者にそのまま渡る。承認する人も読む |
| `reference` | 文字列 | 任意 | 1〜256 字。呼ぶ側の記録の番号など。カードと依頼文に出る |
| `dataClass` | 文字列 | 任意 | `public`、`internal` (既定)、`confidential`、`customer-data`、`personal-data`。高いほど、受けられる作業者が減る |

知らない項目は `CONCORDIA_INVALID_ARGUMENT`。応答は `{ delegation, created }`。`delegation` は下の「委託の形」、`created` は初めて受けたときだけ真。

- 応答を返した時点で、委託は DB に残っている。
- 同じ `requestKey` で中身が違えば `CONCORDIA_DELEGATION_CONFLICT`。
- 承認を待つ委託は、1 つのサービスで 50 件まで。超えたら `CONCORDIA_BUSY`。
- 秘密の値や資格を `body` に入れない。作業者が読む場所 (URL など) を書く。

## 委託の形

| 項目 | 型 | 説明 |
|---|---|---|
| `id` | 文字列 | 委託の番号 |
| `requestKey`、`project`、`title`、`reference` | | 頼んだときの値。`project` は code に直した物。`body` は返さない |
| `state` | 文字列 | 下の表 |
| `final` | 真偽 | 真なら、もう変わらない |
| `reason` | 文字列か null | 人が読む説明。`needs-human`、`rejected`、`failed` などのとき |
| `result` | `{ summary, resultUrl:文字列か null }` か null | `done` と `failed` のとき (無いこともある)。`summary` は 4000 字まで |
| `createdAt`、`updatedAt` | UNIX エポックのミリ秒 | |

| `state` | 意味 | `final` |
|---|---|---|
| `awaiting-approval` | 持ち主の承認を待っている。承認の後で積めなかったときも、持ち主が押し直せるので、ここに戻る (`reason` に理由) | 偽 |
| `queued` | 承認された。受け手を待っている | 偽 |
| `running` | 受け手が精査か作業をしている | 偽 |
| `done` | 終わった。精査で「もう済んでいる」と分かったときも `done` で、`result` は null、`reason` に説明 | 真 |
| `failed` | 作業が失敗した。途中まで変わったものが残りうる。引き受ける作業者がいなかったときも `failed` で、`result` は null (作業は始まっていない) | 真 |
| `needs-human` | 人が決めないと進めない、と受け手が返した。作業は始まっていない | 真 |
| `rejected` | 精査で断られた。作業は始まっていない | 真 |
| `unknown` | 渡した後に受け手の返事が途絶えた。自動では渡し直さない。遅れて結果が届けば `done` か `failed` に変わる。7 日たっても届かなければ、このまま終わりにする | 初めは偽、7 日で真 |
| `dismissed` | 持ち主が見送った | 真 |
| `expired` | 承認の期限 (既定 7 日) が過ぎた | 真 |
| `withdrawn` | 頼んだサービスが取り下げた | 真 |

知らない `state` は「終わっていない」と読む。

## `0x0c02` `delegation.watch`

要求は `ctx` と `id` (委託の番号)。委託が終わるのを待つだけのチェーン。頼むことも、取り下げることもしない。

| 項目 | 内容 |
|---|---|
| `timeoutMs` | 86400000 (24 時間。`FORMAT_API.md` 3.3 節の上限) |
| `retainMs` | 3600000 |
| `durable` | `false`。読むだけなので |
| `cancel` | `cooperative`。見守りをやめるだけで、委託は続く |
| 同時に進める数 | 1 つのサービスで 256 |

```text
delegation-watch                 委託が終わる (final) のを待つ
└─ changed × 変わった回数 (上限 30)   見守りの間に、委託の state が変わった記録
```

| 単位 | 必須 | 結果 | 失敗 |
|---|---|---|---|
| `changed`。`key` は変わった後の `state` | 任意 | `{ delegation }` (変わった後の姿) | しない |

- **`data` は `{ delegation }`。** `pending` の間も、初めの応答から今の姿が入る。
- **委託が終わったら、根は `succeeded`。** 失敗、見送り、期限切れも `succeeded` で、中身は `data.delegation.state` で読む。終わった委託なら、1 秒以内に終端で答える。
- 根が `succeeded` にならないのは、見守りを続けられないときだけ (期限の `timed_out`、取消、`interrupted`)。どれも `effect` は `none` で、**委託の失敗ではない。**
- 期限が来たら、新しい `chain` で見守り直す。Concordia が再起動して `ReadChain` が `CHAIN_NOT_FOUND` になったときも同じ。委託は続いている。
- `changed` は、済んだことの記録で、人の返事を待つ単位ではない。足した時点で `succeeded` になる。短い間に続けて変わったら、一つにまとめることがある。
- 渡す `unitLimit` は 31。小さければ、`changed` を足せる数だけ足し、終わりは必ず送る。
- `changed` を単位にするのは、`data` だけが変わっても封筒の `seq` が進まず、push にならないため (`stateful-process-chain.md` の「push」)。

## `0x0c03` `delegation.read`

要求は `ids` (1〜50 個、重なり不可)。応答は `delegations` (要求の順) と `missing` (無い番号と、ほかのサービスの番号)。
番号は 200 byte までの文字列なら、この口の形でなくても `missing` に入れて返す。

## `0x0c04` `delegation.withdraw`

要求は `id` と `reason` (任意、1〜400 字)。応答は `{ delegation, withdrawn }`。
取り下げられるのは、承認を待っている間と、承認の後でまだ受け手に渡していない間だけ。渡した後は `withdrawn` が偽で、委託は続く。

## error

| 番号 | `code` | `retryable` | 条件と復旧 |
|---|---|---|---|
| `0x0c01` | `CONCORDIA_VERSION_UNSUPPORTED` | 0 | 版が違う |
| `0x0c02` | `CONCORDIA_UNAUTHENTICATED` | 0 | 資格を取り直して、一度だけやり直す |
| `0x0c03` | `CONCORDIA_FORBIDDEN` | 0 | このサービスには開いていない。Cernere の登録を見直す |
| `0x0c04` | `CONCORDIA_INVALID_ARGUMENT` | 0 | 要求の形。`message` に項目の名前 |
| `0x0c05` | `CONCORDIA_BUSY` | 1 | 混んでいるか、承認待ちが多い。時間を置く |
| `0x0c06` | `CONCORDIA_UNAVAILABLE` | 1 | DB か台帳が使えない。同じ `requestKey` で送り直してよい |
| `0x0c07` | `CONCORDIA_PROJECT_UNREGISTERED` | 0 | `project` が登録に無い |
| `0x0c08` | `CONCORDIA_DELEGATION_CONFLICT` | 0 | 同じ `requestKey` で中身が違う |
| `0x0c09` | `CONCORDIA_DELEGATION_NOT_FOUND` | 0 | 番号が無い。ほかのサービスの物でも同じ |

チェーンの共通の error (`0x04xx`) は AIFormat のとおり。

## 状態の決め方

`state` は、提案 (`launch_proposals`) と連合のタスク台帳の今から作る。変わるたびに `service_delegations` に残し、見守りへ送る。

| 提案 | 台帳のタスク | `state` |
|---|---|---|
| 承認待ち、積めなかった | - | `awaiting-approval` |
| 見送り | - | 取り下げを頼まれていれば `withdrawn`、そうでなければ `dismissed` |
| 期限切れ | - | `expired` |
| 承認済み | 待ち | `queued` |
| 承認済み | 貸し出し中 (精査も作業も) | `running` |
| 承認済み | 終わり | `done`、`failed`、`needs-human`、`rejected` |
| 承認済み | 貸し出しの期限が切れ、結果が分からない | `unknown` |
| 承認済み | 無い | 取り下げなら `withdrawn`、そうでなければ `unknown` |

- 終わった委託 (`final`) は、もう読み直さない。
- 台帳は DB に残る。Concordia が再起動しても、待っている仕事は待ち続け、渡した仕事は受け手の物のまま結果を待つ。
- 台帳へ積む時は、提案の番号を鍵にする。積んだ直後に止まっても、同じ提案から二度は積まない。

## 受け入れケース

| 入力、状況 | 期待結果 |
|---|---|
| 同じ要求を二度送る | 同じ `id`。`created` は二度目だけ偽。提案は 1 件 |
| 承認の前に再起動する | 承認待ちのまま。承認すれば 1 件だけ積まれる |
| 渡した後に再起動し、受け手が結果を返す | `done`。二度は渡らない |
| 見守りの間に、断られる | `changed` が届き、根は `succeeded`、`data.delegation.state` は `rejected` |
| `unitLimit` が 1 | `changed` は無く、終わりだけが届く |
| ほかのサービスの番号を読む | `missing` に入る |
| この口の形でない番号を混ぜて読む | その番号だけが `missing` に入り、ほかは読める |
| 権限が `delegation:read` だけのサービスが頼む | `CONCORDIA_FORBIDDEN` |
