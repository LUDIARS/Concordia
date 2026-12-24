---
type: interface
title: "Nexus の API"
service: concordia
domain: http-interface
status: implemented
related:
  - ./README.md
  - ./federation-socket.md
  - ../feature/nexus-cc-intake.md
  - ../feature/nexus-cc-dictionary.md
  - ../feature/cc-web-screens.md
updated: 2026-12-25
---

# Nexus の API

一覧と共通の決まりは [README.md](README.md)。各自の Nexus が送る・取りに来る口と、その報告から作る画面の口を載せる。
仕事の貸し出しと会話が流れる WebSocket は [federation-socket.md](federation-socket.md)。

本文の欄と値域は、次の 2 つに書いてある。ここには写さず、章へリンクする。

- 観測・カード・使用量・フック・作業・提案・会話: [Nexus → Cc の観測とカードの受け口](../feature/nexus-cc-intake.md) (以下「受け口」)
- 配る辞書: [Cc の組織の辞書を Nexus が受け取る約束](../feature/nexus-cc-dictionary.md) (以下「辞書の約束」)

## 共通

### 誰が呼べるか (README に足す分)

| 呼び名 | 通る相手 | 断るとき (上から順に見る) |
|---|---|---|
| **拠点** | loopback か tailnet から、`x-concordia-site-id` と `authorization: Bearer <トークン>` が、登録済みで失効していない拠点と一致 | 403 `not_public`、403 `remote_not_allowed`、503 `nexus_unavailable` (連合の口を立てていない)、401 `unauthorized` |
| **持ち主** | Cernere の SSO で名乗り、`CONCORDIA_NEXUS_OWNERS` で 1 つ以上の拠点と結ばれた人。管理者・管理トークン・鍵では代われない | 403 `owner_only` |

拠点のトークンは `/federation/ws` と同じ物。

### 見せる範囲

見る口は、管理者に全拠点、拠点の持ち主に自分の拠点だけを返す。それ以外の人 (管理トークンの無い手元の画面を含む) には
**断らずに空** を返す。空は「無い」と「見せない」を区別しない。例外 (作業の `org` と `/v1/work/repos`) は節に書く。

### 受ける口 (POST) の決まり

- 大きさは口ごとの上限までで、超えると 413 ではなく 400 `invalid_body` (`detail` は `body: too large`)。1 MiB を超えた分だけが 413。
- `detail` は README の形ではなく、場所と理由の文字列 1 つ (`body.items[3].title: …`)。値は入らない。
- 1 件でも形が違えば、1 件も残さない。知らない鍵も断る。長さは、断りの無い限り UTF-8 のバイト数。
- 旗が切の口は、名乗りを確かめた後で 503 (`…_disabled`)。DB が無ければ 503 (`…_unavailable`)。
- どの報告も、同じ本文を何度送ってもよい。切断と 5xx の後は、同じ本文 (か、より新しい中身) を送り直して確かめる。
  待ち方は [受け口 第 5 章](../feature/nexus-cc-intake.md#5-使用量-post-v1nexususage)。

| 旗 | 効く口 | 切のとき |
|---|---|---|
| `CONCORDIA_FEDERATION_LISTEN` | 「拠点」の口すべて | 503 `nexus_unavailable` |
| `CONCORDIA_NEXUS_USAGE` | `POST /v1/nexus/usage` | 503 `nexus_usage_disabled` |
| `CONCORDIA_NEXUS_HOOK_LOG` | `POST /v1/nexus/hooks` | 503 `nexus_hook_log_disabled` |
| `CONCORDIA_NEXUS_WORK` | `POST /v1/nexus/work` | 503 `nexus_work_disabled` |
| `CONCORDIA_NEXUS_PROPOSALS` | 提案の POST (結果の受け取りの印を含む) と、採用・却下 | 503 `nexus_proposals_disabled` |
| `CONCORDIA_ORG_WRITE` | 辞書の返事と、提案の採用 | 503 `org_write_disabled` |
| `CONCORDIA_SESSION_CHAT` | 会話の口すべて | 503 `session_chat_disabled` |

提案・辞書・共有メモリの口は組織モードだけ。ソロでは、名乗りを見る前に 404 `not_found` (`detail` は `organization features are not registered in solo mode`)。

## 補足

`nexus` は各自の Nexus。`cli` と `mcp` は[操作の一覧](../feature/cc-interfaces.md)から来る。

`/v1/nexus/` の下のほかの道は 404 `not_found`。`/v1/cost`・`/v1/harness`・`/v1/work` の下のほかの道は、理由付きの 404 `not_ported`。

---

## Nexus が送る口・取りに来る口

## nexus.observations-report

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が、いま動いている走行と終わった走行の様子を知らせる |
| 認証と認可 | 拠点 |
| 副作用 | Cc のメモリの写しを置き換える。DB には書かない |
| 大きさ | 64 KiB、観測 200 件 |

要求は [受け口 第 2 章](../feature/nexus-cc-intake.md#2-観測-post-v1nexusobservations)。そこに無い値域:

| 項目 | 値域 |
|---|---|
| `snapshotId`、`eventId`、`projectKey`、`taskKeys[]` | 1〜100 バイト |
| `provider` | 1〜40 バイト |
| `nativeSessionId` | 1〜200 バイト。1 回の報告の中で重複しない。使用量・フック・作業の `runId` は英数字と `._:/@[]-` だけなので、同じ字だけを使う |
| `prUrl` | 9〜500 バイト。`https://` で始まり、空白を含まない |

応答 200: `ok:true`、`accepted` / `ignored` / `removed` (整数)。

状態:

| 今の写し | 起きること |
|---|---|
| 無い、または `revision` が同じか新しい | 置き換え、受けた時刻を進める (`accepted`) |
| 送られた `revision` の方が小さい | 何もしない (`ignored`) |
| `complete:true` の報告に無い走行 | 外す (`removed`) |
| 受けてから 15 分 / 24 時間 | 古い印を付けて見せる / 捨てる |
| Cc の再起動、拠点の失効 | 全部消える。次の報告で戻る |

| 入力・状況 | 期待結果 |
|---|---|
| 小さい `revision` と、`complete` に無い走行 | テスト済み: `nexus_intake_test.cpp` |
| 名乗りが違う・公開側・連合の口が無い | 401・403・503。テスト済み: `nexus_intake_test.cpp` |
| 201 件 | 400 `invalid_body`、写しは変わらない |

## nexus.cards-report

| 項目 | 内容 |
|---|---|
| 目的 | Nexus で開いている「人の判断」と「人の作業」を、管制カードに写す |
| 認証と認可 | 拠点 |
| 副作用 | 管制カードを開く・写し直す・閉じる |
| 大きさ | 64 KiB、カード 100 件 |

要求は [受け口 第 3 章](../feature/nexus-cc-intake.md#3-カード-post-v1nexuscards)。そこに無い値域:

| 項目 | 値域 |
|---|---|
| `cardId` | 1〜100 バイト。1 回の報告の中で重複しない |
| `runId` | 1〜200 バイト |
| `summary` | 1〜4000 バイト。超えると報告ごと断る。300 文字に切るのは、この検査を通った後 |
| `humanAction` | 1〜2000 バイト。任意 |
| `projectKey` | 1〜100 バイト。任意 |

応答 200: `ok:true`、`opened` / `refreshed` / `closed` (整数)。DB が無ければ 503 `cards_unavailable`。

状態:

| Cc のカード | 報告に載っている | `complete:true` の報告に無い |
|---|---|---|
| 無い、または閉じた | 新しく開く | 変わらない |
| 開いている | 中身を写し直す | `resolved_at_source` で閉じる |
| 人が捨てた | 変えない (数にも入らない) | 変わらない |

カードごとに順に書く。途中で 5xx になったら、同じ本文を送り直せば残りがそろう。

| 入力・状況 | 期待結果 |
|---|---|
| 開く・写し直す・閉じる・開き直す・捨てた物 | テスト済み: `nexus_intake_test.cpp` |
| 日本語 1,334 文字 (4,002 バイト) の `summary` | 400 `invalid_body`、1 枚も変わらない |

## nexus.answers-list / nexus.answers-ack

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が、カードへの持ち主の答えを取りに来て、受け取った印を付ける |
| 口 | `GET /v1/nexus/answers`、`POST /v1/nexus/answers/ack` |
| 認証と認可 | 拠点。自分の拠点の答えだけ |
| 副作用 | 一覧は無し。ack は渡し済みにする |
| 大きさ | ack の本文 16 KiB、100 件 |

一覧の応答 200: `schemaVersion:1`、`answers[]` (まだ渡していない物を、答えた順に 100 件まで)。

| 項目 | 型 | 内容 |
|---|---|---|
| `answerId` | 文字列 | ack に使う ID |
| `cardId` | 文字列 | Nexus 側のカードの ID |
| `answer` | 文字列 | 1〜2000 文字 |
| `answeredBy` | 文字列 | Cernere の利用者 ID。Nexus は自分の持ち主かを確かめてから使う |
| `answeredAt` | ISO 8601 | 答えた時刻 |

ack の要求は `answerIds` だけ (必須、0〜100 件、1 つ 1〜100 バイト)。応答 200: `ok:true`、`acked` (今回渡し済みにした件数)。
DB が無ければ 503 `answers_unavailable`。

状態: 渡す前に答え直されると、同じ `answerId` のまま `answer` と `answeredAt` が新しくなる。取りに来てから ack するまでの間に
答え直されると、**ack は新しい答えも渡し済みにし、新しい答えは二度と返らない**。呼ぶ側は、ack の直前に一覧を読み直し、
`answeredAt` が手元と同じ物だけを ack すれば、この隙を狭められる。知らない ID、ほかの拠点の ID、もう渡し済みの ID は、数えずに 200。

| 入力・状況 | 期待結果 |
|---|---|
| ack しないで、もう一度取りに来る | 同じ答えが返る。テスト済み: `nexus_intake_test.cpp` |
| ほかの拠点の `answerId` を ack | `acked:0`。テスト済み: `nexus_intake_test.cpp` |

## nexus.usage-report

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が動かした仕事 1 本ごとの使用量を集める |
| 認証と認可 | 拠点 |
| 副作用 | 表 `nexus_run_usage` に足すか置き換える。同じ `assignmentId` の、結果のフレームから作った行を消す |
| 大きさ・旗 | 256 KiB、200 件。`CONCORDIA_NEXUS_USAGE=1` |

要求は [受け口 第 5 章](../feature/nexus-cc-intake.md#5-使用量-post-v1nexususage)。`runs` は空でもよい (「使った分は無い」の知らせ)。
応答 200: `ok:true`、`accepted` / `ignored`。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `nexus_usage_disabled` | 503 | 旗が切 | 手元に残し、間を空けて送り直す |
| `nexus_usage_unavailable` | 503 | DB が無い | 同上 |

状態:

| 残っている行 | 起きること |
|---|---|
| 無い、または `revision` が小さい | 置き換える (`accepted`) |
| `revision` が同じ | 中身は変えない (`ignored`)。どちらも `running` なら、受けた時刻だけ進める。**数が同じでも `outcome` を変えるときは `revision` を増やす** |
| `revision` が大きい | 何もしない (`ignored`) |

| 入力・状況 | 期待結果 |
|---|---|
| 同じ本文の再送、古い報告 | 増えない。テスト済み: `nexus_usage_test.cpp` |
| 配った仕事の結果と報告の両方が届く | 報告の行だけが残る。テスト済み: `nexus_usage_test.cpp` |

## nexus.hooks-report

| 項目 | 内容 |
|---|---|
| 目的 | Nexus のフックが何を通し、何を止めたかを集める |
| 認証と認可 | 拠点 |
| 副作用 | 表 `nexus_hook_events` に足す |
| 大きさ・旗 | 256 KiB、500 件。`CONCORDIA_NEXUS_HOOK_LOG=1` |

要求は [受け口 第 6 章](../feature/nexus-cc-intake.md#6-フックの記録-post-v1nexushooks)。`hook`・`tool`・`reasonCode` に鍵の形があっても断る。
応答 200: `ok:true`、`accepted` / `ignored` (再送と、保存期間を過ぎた物)。旗が切なら 503 `nexus_hook_log_disabled`、DB が無ければ 503 `nexus_hook_log_unavailable`。

状態: 同じ拠点の同じ `eventId` は 1 度だけ残り、後から直せない。中身の違う再送も `ignored` になる。

| 入力・状況 | 期待結果 |
|---|---|
| 再送、別の拠点の同じ ID | 1 行のまま、別の行。テスト済み: `nexus_hook_log_test.cpp` |
| 文や道の入った名前、鍵の形、先の時刻 | 400、1 件も残らない。テスト済み: `nexus_hook_log_test.cpp` |

## nexus.work-report

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が、誰がどのプロジェクトで何の作業をしているかを知らせる |
| 認証と認可 | 拠点 |
| 副作用 | 表 `nexus_work_items` を書き換える |
| 大きさ・旗 | 256 KiB、200 件。`CONCORDIA_NEXUS_WORK=1` |

要求は [受け口 第 7 章](../feature/nexus-cc-intake.md#7-作業の一覧-post-v1nexuswork)。題は 80 文字かつ 320 バイトまで。
応答 200: `ok:true`、`accepted` / `ignored` / `removed`。旗が切なら 503 `nexus_work_disabled`、DB が無ければ 503 `nexus_work_unavailable`。

状態:

| 残っている作業 | 起きること |
|---|---|
| 無い、または `revision` が同じか小さい | 書き直し、受けた時刻を進める (`accepted`) |
| `revision` が大きい | 何もしない (`ignored`) |
| `complete:true` に無く、`done`・`stopped` でない | 消す (`removed`) |

`complete:true` は 1 回の本文で全部を表す。終わっていない作業が 200 件を超える拠点は `complete:false` で送る。

| 入力・状況 | 期待結果 |
|---|---|
| 再送・古い報告・`complete` | テスト済み: `nexus_work_test.cpp` |
| 81 文字の題、鍵の形の題 | 400、1 件も残らない。テスト済み: `nexus_work_test.cpp` |

## nexus.proposal-submit

| 項目 | 内容 |
|---|---|
| 目的 | 本人が決めた、組織の辞書の直し案を出す |
| 認証と認可 | 拠点。組織モード |
| 副作用 | 提案を 1 件、待ちで残す。辞書は変わらない |
| 大きさ・旗 | 512 KiB、1 件。`CONCORDIA_NEXUS_PROPOSALS=1` |

要求は [受け口 第 8 章](../feature/nexus-cc-intake.md#8-辞書の更新の提案-post-v1nexusproposals)。`kind` が `rule` の `key` は、運用ルールの ID そのもの。
配る一覧の名前 (`operation.<ID>`) を入れると、別の新しいルールの提案になる。

応答 200: `ok:true`、`id` (Cc の側の ID)、`state` (`pending` / `accepted` / `rejected`)、`duplicate` (前に受けた同じ提案なら `true`)。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `proposal_id_reused` | 409 | 同じ `proposalId` で中身が違う | 新しい `proposalId` で出す |
| `too_many_pending` | 429 | その拠点の待ちが 100 件 | 人が決めるのを待つ |
| `nexus_proposals_disabled` / `nexus_proposals_unavailable` | 503 | 旗が切 / 辞書か DB が無い | 手元に残し、間を空けて送り直す |

状態: 送り直しは、待ち・採用・却下のどの状態でも、1 件のまま今の `state` を返す。`proposedAt` だけの違いは同じ提案とみなす。

| 入力・状況 | 期待結果 |
|---|---|
| 再送、同じ ID で別の中身、101 件目 | テスト済み: `nexus_proposals_test.cpp` |
| 承諾の印の無いメモリ | 400。テスト済み: `nexus_proposals_test.cpp` |

## nexus.proposal-base

Nexus が提案を作る前に、元の版を知るための口。拠点。副作用なし。旗が切でも読める。

要求は、クエリの `kind` (必須。`skill` / `memory` / `rule` / `inject`) と `key` (必須。英数字で始まる英数字と `._-`、1〜64 文字、`..` は不可)。

| 項目 | 型 | 内容 |
|---|---|---|
| `schemaVersion` | 整数 | 1 |
| `kind`・`key` | 文字列 | 渡した値 |
| `connected` | 真偽 | その種類を書ける辞書があるか。今はどれも `true` |
| `version` | 文字列か null | 今の版。null は「まだ無い」 |
| `contentSha256` | 文字列か null | 今の中身の SHA-256 |

| code | status | 条件 |
|---|---|---|
| `invalid_kind` / `invalid_key` | 400 | 値域の外。今ある運用ルールでも、ID に日本語などが入っていれば `invalid_key` になる |

| 入力・状況 | 期待結果 |
|---|---|
| 無い `key` | 200、`version:null` |
| 採用の後 | 次の版が返る。テスト済み: `nexus_proposals_test.cpp` |

## nexus.proposal-results / nexus.proposal-results-ack

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が、採用と却下の結果を取りに来て、受け取った印を付ける |
| 口 | `GET /v1/nexus/proposals/results`、`POST /v1/nexus/proposals/results/ack` |
| 認証と認可 | 拠点。自分の拠点の提案だけ |
| 副作用 | 一覧は無し。ack は渡し済みにする |
| 大きさ・旗 | ack の本文 32 KiB、100 件。ack だけは `CONCORDIA_NEXUS_PROPOSALS=1` が要る。切の間も結果は読め、印は付かない |

一覧の応答 200: `schemaVersion:1`、`results[]` (決まった順に 100 件まで): `proposalId`、`kind`、`key`、`result` (`accepted` / `rejected`)、
`version` (採用でできた版。却下は null)、`note` (一言か却下の理由。無ければ null)、`decidedBy`、`decidedAt`。

ack の要求は `proposalIds` だけ (必須、0〜100 件、1 つ 1〜200 バイト)。応答 200: `ok:true`、`acked`。
待ちの提案・知らない ID・もう渡し済みの ID は数えずに 200。決まった結果は変わらないので、送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| ack するまで返り、ほかの拠点の分は返らない | テスト済み: `nexus_proposals_test.cpp` |
| 決まってから 180 日 (既定) | ack していなくても消える |

## nexus.dictionary-list

| 項目 | 内容 |
|---|---|
| 目的 | Nexus が、配る物の一覧か、前の印の後に変わった物を取る |
| 認証と認可 | 拠点。組織モード |
| 副作用 | `CONCORDIA_ORG_WRITE=1` のとき、差し込み・ルール・テンプレートの今の中身を写して版を足してから答える。Nexus の側に見える効果は、新しい版が一覧に出ることだけ |

要求は、クエリの `since` (任意。前の `cursor`)。応答は [辞書の約束 第 2 章](../feature/nexus-cc-dictionary.md#2-一覧-get-v1nexusdictionarysince印)。
件数の上限は無い。壊れた `since` は断らずに全部を返す (`complete:true`)。DB が無ければ 503 `dictionary_unavailable`。

| 入力・状況 | 期待結果 |
|---|---|
| 印が合わない | 全部を返す。テスト済み: `dictionary_sharing_test.cpp` |
| 変わった物が無い印 | `complete:false`、`items:[]`、同じ `cursor` |

## nexus.dictionary-get

Nexus が、配る物 1 つの、ある版の中身を取る。拠点。組織モード。副作用なし。`:version` は 1 以上の整数。`:name` は百分率の符号で送る。

応答は [辞書の約束 第 3 章](../feature/nexus-cc-dictionary.md#3-中身-get-v1nexusdictionarykindnameversion)。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_version` | 400 | 版が 1 以上の整数でない | 一覧の版を使う |
| `not_found` | 404 | 種類か名前が無い | 一覧から取り直す |
| `version_not_found` | 404 | その版が無いか、「消した」という版 | 一覧から取り直す |
| `removed` | 410 | 辞書から消えた。前の版も渡さない | 本人に「消えた」と見せる |

| 入力・状況 | 期待結果 |
|---|---|
| 消した物の前の版 | 410 `removed` |
| 中身の SHA-256 | `sha256` と一致する |

## nexus.dictionary-installs

| 項目 | 内容 |
|---|---|
| 目的 | 本人が入れた・断った・外したという返事を受ける |
| 認証と認可 | 拠点。組織モード |
| 副作用 | 拠点と物と版ごとに、最後の返事を残す |
| 大きさ・旗 | 256 KiB、200 件。`CONCORDIA_ORG_WRITE=1` |

要求と応答は [辞書の約束 第 5 章](../feature/nexus-cc-dictionary.md#5-返事-post-v1nexusdictionaryinstalls)。`name` は 200 バイトまで。`reason` は鍵の形を伏せてから残す。
`rejected[]` の `error` は `unknown_version` か `hash_mismatch`。その 1 件だけを残さず、ほかは残す。

状態: 同じ物の同じ版について、`decidedAt` が前より新しい返事だけが置き換える。同じか古ければ `ignored`。

| 入力・状況 | 期待結果 |
|---|---|
| 版ごとの返事と、管理の一覧 | テスト済み: `dictionary_sharing_test.cpp` |
| 旗が切 | 503 `org_write_disabled`。Nexus は返事を手元に残す |

---

## 報告から作る口

## nexus.observations-list

観測の写しをそのまま見る。入口 ([見せる範囲](#見せる範囲))。副作用なし。要求は無し。

応答 200: `sites[]` (拠点 ID の順)、その中の `observations[]` (走行 ID の順)。

| 項目 | 型 | 内容 |
|---|---|---|
| `site_id` | 文字列 | 拠点 |
| `nativeSessionId`・`provider`・`environment`・`state`・`revision`・`observedAt`・`lictor`・`taskKeys` | 受けた値 | `lictor` は送られなければ `unknown` |
| `projectKey`・`prUrl` | 文字列か null | 送られなければ null |
| `receivedAt` | ISO 8601 | Cc が受けた時刻 |
| `stale` | 真偽 | 受けてから 15 分を過ぎた |

`eventId` は返さない。`nexus_unavailable` (503) は、観測の置き場が無いときだけ。

| 入力・状況 | 期待結果 |
|---|---|
| 管理者・持ち主・ほかの人 | 全拠点・自分の拠点・空。テスト済み: `nexus_intake_test.cpp` |
| Cc の再起動の直後 | `sites:[]` |

## usage.report

使用量を、期間・プロジェクト・契約・プロバイダ・拠点ごとに足して返す。入口 ([見せる範囲](#見せる範囲))。副作用なし。旗が切でも読める。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `unit` | 文字列 | 任意 | `day` (既定) / `week` |
| `days` | 整数 | 任意 | 1〜366。今日を含む日数。既定は `day` で 7、`week` で 28。`week` では、頭を月曜へ広げる |

応答 200 (`cache-control: private, no-store`): `schemaVersion`、`from`、`to`、`unit`、`timeZone` (`Asia/Tokyo`)、`total`、`sites[]`、`periods[]`、`projects[]`、`contracts[]`、`providers[]`、`ccAi`。

- 合計の形はどれも `runs`、`unknownRuns`、`inputTokens`、`outputTokens`、`cacheReadTokens`、`cacheCreationTokens`、`costUsd`。使用量の分かる仕事が 1 つも無いときのトークン数、送られていないキャッシュと金額は null。
- `total` は、行が無く、報告の続いている拠点も無ければ null。`ccAi` は管理者だけで、ほかは null。
- `sites[].state` は `reported` / `stale` / `tasks_only` / `unreported` ([受け口 第 5 章](../feature/nexus-cc-intake.md#5-使用量-post-v1nexususage))。`lastReportedAt` は報告が無ければ null。
- `projects[]` の `projectKey` が null の行は、プロジェクトの無い仕事。

| code | status | 条件 |
|---|---|---|
| `invalid_unit` / `invalid_days` | 400 | 値域の外 |
| `nexus_usage_unavailable` | 503 | DB が無い |

| 入力・状況 | 期待結果 |
|---|---|
| 日本時間の 0 時の前後 | 別の日に入る。テスト済み: `nexus_usage_test.cpp` |
| 報告の無い拠点 | 0 でなく null。テスト済み: `nexus_usage_test.cpp` |

## usage.overview

費用の画面の上段。今日と直近 7 日 (日本時間) の合計と、動いている走行。入口 ([見せる範囲](#見せる範囲))。副作用なし。要求は無し。

| 項目 | 内容 |
|---|---|
| `windows.daily`・`windows.weekly` | `headOffice`、`subsidiaries[]`、`totalTokens` (分かる行が無ければ null)、`label` (期間の文字) |
| `headOffice` | `id:null`、`name`、`tokens` (Cc 自身の AI。管理者でないか、記録の表が無ければ null)、`source:"cc_ai"` |
| `subsidiaries[]` | 拠点ごとに `id`、`name`、`tokens` (不明なら null)、`source:"nexus"`、`state` |
| `channels[]` | 15 分以内に「動いている」と報告された走行を、多い順に。`sessionId`、`channelId:null`、`provider`、`contextTokens:null`、`costTokens` |

`tokens` は入力と出力の和。キャッシュは含めない。`channels` は 500 件まで。DB が無ければ 503 `nexus_usage_unavailable`。

| 入力・状況 | 期待結果 |
|---|---|
| 同じ使用量での、TS 版との形の一致 | テスト済み: `nexus_usage_test.cpp` |
| 数の変わらない長い走行の送り直し | `channels` に残る。テスト済み: `nexus_usage_test.cpp` |

## usage.timeseries

使用量の折れ線。入口 ([見せる範囲](#見せる範囲))。副作用なし。

要求: `since` (任意。秒の UNIX 時刻、0 以上。既定は 24 時間前)、`bucket` (任意。秒、1 以上。既定は 600)。**値域の外と数でない値は、断らずに既定に戻す。**

応答 200: `bucketSec`、`points[]`、`providers` (プロバイダの名前 → 点の配列)、`providerPoints[]` (`provider` の付いた点)。
点は `ts` (区切りの頭の秒)、`sessions` (走行の数)、`contextTokens` (集めないので常に 0)、`spentTokens`。

走行 1 本の分は、全部、最後に使った時刻の区切りに入る。点の数に上限は無く、点の無い区切りは載せない。DB が無ければ 503 `nexus_usage_unavailable`。

| 入力・状況 | 期待結果 |
|---|---|
| `since=abc` | 200、24 時間前から |
| 同じ使用量での、TS 版との形の一致 | テスト済み: `nexus_usage_test.cpp` |

## usage.limit-timeseries / usage.limits-latest

契約プランの残量。Cc は集めないので、TS 版の「未計測」の形だけを返す。入口。副作用なし。クエリは読まない。DB が無くても 200。

| 口 | 応答 200 |
|---|---|
| `GET /v1/cost/limit-timeseries` | `points:[]`、`providers:{}` |
| `GET /v1/cost/limits/latest` | `providers[]` に固定の 4 件 (`key` は `chatgpt`・`claude`・`gemini`・`grok`)。`provider`、`label` のほか、`plan`・`usedWeeklyPct`・`remainWeeklyPct`・`resetWeeklyAt`・`sampledAt` は全部 null |

固有の error は無い。値を 0 でなく null と読めることだけを約束する。

## hooks.list

フックの記録を新しい順に見る (画面「ハーネス監査ログ」)。入口 ([見せる範囲](#見せる範囲))。副作用なし。旗が切でも読める。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `session_id` | 文字列 | 任意 | 走行 ID |
| `decision` | 文字列 | 任意 | `allow` / `deny` / `warn`。ほかの値は、断らずに無視する |
| `event` | 文字列 | 任意 | `inject` / `gate` / `block` / `start_prompt` / `override`。同上 |
| `limit` | 整数 | 任意 | 1〜1000 に丸める。既定 100 |

応答 200: `audit[]` と `summary[]` (`decision`、`count`)。`audit[]` の欄は [受け口 第 6 章](../feature/nexus-cc-intake.md#6-フックの記録-post-v1nexushooks)の表のとおりで、
`id` は `<拠点>/<eventId>`、`ms` はかかった時間、`created_at` は epoch ms。**`summary` は絞り込みに関わらず**、見せてよい拠点の保存期間内の全部を数える。
DB が無ければ 503 `nexus_hook_log_unavailable`。

| 入力・状況 | 期待結果 |
|---|---|
| 絞り込み・件数・並び | テスト済み: `nexus_hook_log_test.cpp` |
| 持ち主でも管理者でもない人 | どちらも空。テスト済み: `nexus_hook_log_test.cpp` |

## work.list

作業の一覧。副作用なし。旗が切でも読める。応答の形は [受け口 第 7 章](../feature/nexus-cc-intake.md#7-作業の一覧-post-v1nexuswork)の「見る口」。

| 項目 | 内容 |
|---|---|
| 認証と認可 | SSO で名乗った人か、[閲覧](README.md#誰が呼べるか)。どちらでもなければ 403 `loopback_only` |
| 要求 | クエリの `scope` (任意)。`mine` (既定) / `org` |

| `scope` | 見えるもの |
|---|---|
| `mine` | 自分が持ち主の拠点の作業。管理者にも、他人の分は出さない。名乗っていない人には空 |
| `org` | 全員の、プロジェクトごとの件数と状態。`CONCORDIA_NEXUS_WORK_ORG_DETAILS=1` で、名乗った人か管理者にだけ `items[]` も出る |

`state` は `active` / `waiting` / `blocked` / `done` / `stopped` / `unknown`。終わっていない作業は、15 分報告が無いと `unknown` (`reportedState` は送られた値のまま)。件数の上限は無い。

| code | status | 条件 |
|---|---|---|
| `invalid_scope` | 400 | `mine`・`org` 以外 |
| `nexus_work_unavailable` | 503 | DB が無い |

| 入力・状況 | 期待結果 |
|---|---|
| 自分だけ・組織の既定・組織の詳しい表示 | テスト済み: `nexus_work_test.cpp` |
| 名乗りの無い公開側 | 件数も見せずに 403。テスト済み: `nexus_work_test.cpp` |

## work.repos

画面「Work」の一覧。プロジェクト 1 つを、TS 版のリポジトリ 1 つの形で返す。認証と認可・error は [`work.list`](#worklist) と同じ。要求は無し。副作用なし。

応答 200: `root:""`、`roots:[]`、`refreshing:false`、`cache` (固定の形)、`repos[]`。

| `repos[]` の項目 | 内容 |
|---|---|
| `name`・`path` | プロジェクトの鍵。無い作業は `(プロジェクトなし)` |
| `sessions[]` | 見せてよい、終わっていない作業だけ。`id` (走行 ID。重なれば作業 ID)、`branch:null`、`status` (`active` / `blocked` / `lost`)、`current_task` (題) |
| `work_counts` | 全員の、状態ごとの件数 |
| `updated_at` | 見せてよい作業の、いちばん新しい秒。無ければ null |
| `branch`・`default_branch`・`error` は null、`worktrees:[]`、`extra_worktree_count:0`、`detached:false`、`is_worktree:false`、`on_default_branch:true` | 集めないので固定 |

並びは、動いている作業が 2 つ以上のプロジェクト、新しい順、名前の順。

| 入力・状況 | 期待結果 |
|---|---|
| 鍵・並び・行の、TS 版との一致 | テスト済み: `nexus_work_test.cpp` |

## sessions.list

監視の画面。走行を、動いている・途絶えた・終わったに分けて返す。入口 ([見せる範囲](#見せる範囲))。副作用なし。要求は無し。

応答 200: `active[]`、`lost[]`、`recent_ended[]` (20 件まで)、`repos[]` (`key`、`count`。動いている走行のプロジェクトごとの数)。

| 走行の項目 | 内容 |
|---|---|
| `id`・`provider`・`host` | 走行 ID・プロバイダ・拠点 ID |
| `repo_path` | プロジェクトの鍵。無ければ空文字 |
| `status` | `active`、`ended` (`ended` か `archived`)、`lost` (15 分途絶えたか、状態が `unknown`) |
| `last_seen_at` | 観測の時刻 (秒) |
| `metadata.nexus` | `site_id`、`state`、`environment`、`lictor`、`task_keys`、`pr_url`、`received_at`、`stale` |
| `branch`・`current_task`・`started_at`・`ended_at`・`team_id` など | 集めないので null。`work_phase` と `progress_status` は「未確認」の固定の形 |

観測の置き場が無ければ 503 `nexus_unavailable`。連合の口を立てていないだけなら、200 で全部が空になる。

| 入力・状況 | 期待結果 |
|---|---|
| 行の形とプロジェクトの数 | テスト済み: `monitor_test.cpp` |
| ほかの人の走行 | 数にも混ざらない。テスト済み: `monitor_test.cpp` |

## sessions.conflicts

同じプロジェクトで動いている、ほかの走行を尋ねる。入口 ([見せる範囲](#見せる範囲))。副作用なし。

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repo` | 文字列 | 必須 | checkout の道、`owner/repo`、プロジェクトの鍵のどれか。最後の名前でも照らす |
| `branch` | 文字列 | 任意 | 観測は枝を持たないので、**付けると `conflicts` は必ず空になる** |
| `exclude_session` | 文字列 | 任意 | 除く走行 ID (自分) |

応答 200:

| 項目 | 内容 |
|---|---|
| `repo`・`branch` | 渡した値。`branch` は無ければ null |
| `workspace_root` | 作業の親フォルダを尋ねた。`true` なら、比べずに空を返す |
| `conflicts[]` | `branch` を付けないとき、同じプロジェクトの動いている走行 ([`sessions.list`](#sessionslist) の行) |
| `branches[]` | 1 件以上あれば `{"branch":"(detached)","count":N}` の 1 つ。`branch` を付けたときも数える |

`branch` を付けて尋ねる側は、`conflicts` でなく `branches[0].count` を見る。`repo` が無ければ 400 で、`error` は語でなく文 (`repo query param required`)。

| 入力・状況 | 期待結果 |
|---|---|
| 道・`owner/repo`・プロジェクトの鍵 | どれも同じ走行に当たる。テスト済み: `monitor_test.cpp` |
| 見せてよくない拠点の走行 | 数えない。テスト済み: `monitor_test.cpp` |

## monitor.metrics / monitor.session-metrics

機械と走行の負荷。C++ 版は測らないので、いつも空の形を返す。入口。副作用なし。

| 口 | 応答 200 |
|---|---|
| `GET /v1/monitor/metrics` | `{"snapshot":null}` |
| `GET /v1/monitor/metrics/session/:id` | `session_id`、`window_min` (クエリの値を 1〜1440 に丸める。既定 120、数でなければ null)、`series:[]`。走行の有る無しは確かめない |

`:id` が空か `/` を含めば 404 `not_found`。テスト済み: `monitor_test.cpp`。

## machines.list

拠点ごとの走行の数と、報告が続いているか。入口 ([見せる範囲](#見せる範囲))。副作用なし。要求は無し。

応答 200: `machines[]` (新しく見えた順)。

| 項目 | 型 | 内容 |
|---|---|---|
| `host`・`name` | 文字列 (`name` は null あり) | 拠点 ID と名前 |
| `state` | 文字列 | `reporting` (15 分以内に観測の報告がある) / `unknown` |
| `reason` | 文字列か null | `unknown` のとき `never_reported` (Cc の起動の後に報告が無い) / `report_stale` |
| `active` | 整数か null | 動いている走行。`unknown` なら null |
| `lost`・`ended`・`abandoned` | 整数か null | 報告が 1 度も無ければ null。`abandoned` は常に 0 |
| `connected` | 真偽 | いま `/federation/ws` につながっている |
| `last_seen_at`・`last_report_at` | 秒か null | 最後に見えた時刻・最後の報告 |

観測の置き場が無ければ 503 `nexus_unavailable`。

| 入力・状況 | 期待結果 |
|---|---|
| 1 度も報告の無い拠点、走行 0 件の報告 | null と 0 を分ける。テスト済み: `nexus_usage_test.cpp` |

## control-sessions.list

管制の画面の「動いているセッション」。入口 ([見せる範囲](#見せる範囲))。副作用なし。要求は無し。応答は `cache-control: no-store`。

応答 200: `items[]` (終わっていない走行だけ。プロジェクト、走行 ID の順)。

| 項目 | 内容 |
|---|---|
| `session_id`・`project` | 走行 ID・プロジェクトの鍵 (無ければ空文字) |
| `status` | `working` (`active`)・`human_wait` (`waiting`)・`stalled` (`idle`)・null (`unknown` か、15 分途絶えた) |
| `status_reason` | 上の理由の文 |
| `last_activity_at` | `active` のときだけ観測の秒。ほかは null |
| `updated_at`・`classified_at` | Cc が受けた秒 |
| `progress.tasks.items[]` | 観測の `taskKeys` (`reference`)。状態は常に `unknown` |
| ほか (`branch`・`current_task`・`plan`・`nudge_*` など) | 集めないので null か 0 の固定 |

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `control_disabled` | 409 | 連合の口を立てていない | `CONCORDIA_FEDERATION_LISTEN=1` で起動する |
| `nexus_unavailable` | 503 | 観測の置き場が無い | 起動の設定を確かめる |

行の形と 409 は、テスト済み: `monitor_test.cpp`。

---

## 提案を決める口

## changes.list / changes.get

辞書の更新の提案を見る。組織モード。入口 (管理者には全部、拠点の持ち主には自分が出した分)。副作用なし。旗が切でも読める。応答は `cache-control: private, no-store`。

| 一覧の項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `state` | 文字列 | 任意 | `pending` (既定) / `accepted` / `rejected` / `all` |
| `kind` | 文字列 | 任意 | `skill` / `memory` / `rule` / `inject` |
| `limit` | 整数 | 任意 | 1〜200 に丸める。既定 100。操作の一覧は 500 までを許すが、200 件で切れる |

応答 200: 一覧は `proposals[]` (受けた新しい順)、1 件は `proposal`。

| 項目 | 内容 |
|---|---|
| `id`・`siteId`・`proposalId`・`kind`・`key`・`reason`・`sizeBytes`・`proposedAt`・`receivedAt` | 提案の中身 |
| `state` | `pending` / `accepted` / `rejected` |
| `baseVersion`・`currentVersion` | 元の版と今の版。null は「無い」 |
| `outdated`・`blockedBy` | 今そのまま採用できない理由。`blockedBy` は `base_version_outdated` / `dictionary_kind_unavailable` / null |
| `decidedAt`・`decidedBy`・`note`・`resultVersion` | 決まる前は null |
| `content` | 1 件だけ。決まったメモリは空文字 |
| `current` | 1 件だけ。今の `version` と `content`。無ければ null |
| `diff` | 1 件だけ。待ちのときに `against`・`added`・`removed`・`coarse` (大きすぎて全部を入れ替えと見た)・`lines[]` (`op` は `same` / `add` / `remove`、`text`)。決まった後は null |

| code | status | 条件 |
|---|---|---|
| `invalid_state` / `invalid_kind` | 400 | 値域の外 |
| `proposal_not_found` | 404 | 無いか、見せてよくない |
| `nexus_proposals_unavailable` | 503 | 辞書か DB が無い |

| 入力・状況 | 期待結果 |
|---|---|
| 他人の提案 | 一覧に出ず、開いても 404。テスト済み: `nexus_proposals_test.cpp` |
| 元の版が古い | `outdated:true`。テスト済み: `nexus_proposals_test.cpp` |

## changes.accept / changes.reject

| 項目 | 内容 |
|---|---|
| 目的 | 人が提案を採用して辞書の新しい版にするか、理由を付けて却下する |
| 認証と認可 | [管理](README.md#誰が呼べるか)。組織モード |
| 副作用 | 採用は、辞書に版を足し、提案を採用済みにする。却下は、提案だけを変える |
| 大きさ・旗 | 32 KiB。`CONCORDIA_NEXUS_PROPOSALS=1`。採用は `CONCORDIA_ORG_WRITE=1` も要る |

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `actor` | 文字列 | SSO で名乗っていなければ必須 | 1〜100 バイト、1 行。名乗った人がいれば、その人の ID を残す |
| `note` (採用) | 文字列 | 任意 | 1〜2000 バイト、空白だけは不可 |
| `reason` (却下) | 文字列 | 必須 | 1〜2000 バイト、空白だけは不可 |

応答 200: `ok:true`、`proposal` ([`changes.list`](#changeslist--changesget) の行)。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `proposal_not_found` | 404 | 無い | 一覧を読み直す |
| `proposal_already_decided` | 409 | もう決まっている (`state` 付き) | 1 件を読み直す。同じ操作の再送なら済んでいる |
| `base_version_outdated` | 409 | 今の版が元の版と違う (`baseVersion`・`currentVersion` 付き) | 出した人が、今の版から新しく提案する |
| `owner_consent_required` | 409 | 本人の承諾の無いメモリ | 本人が出し直す |
| `dictionary_refused` | 422 | 辞書の検査に合わない (`reason` 付き)。提案は待ちのまま | 却下するか、直した提案を待つ |
| `dictionary_kind_unavailable` | 503 | その種類の辞書が無い | - |
| `nexus_proposals_disabled` / `org_write_disabled` | 503 | 旗が切 | 旗を立てて起動する |

状態: 辞書へ書いた後、提案を決める前に落ちても、もう一度採用すれば、辞書は同じ中身なので版を増やさずに決まる。応答を受け取れなければ、同じ要求を送り直してよい。

| 入力・状況 | 期待結果 |
|---|---|
| もう同じ中身の辞書 | 版を増やさず採用済み。テスト済み: `nexus_proposals_test.cpp` |
| 名乗りの無い採用、理由の無い却下、辞書の旗が切 | テスト済み: `nexus_proposals_test.cpp` |

## shared-memories.list / shared-memories.versions

採用したメモリを見る。組織モード。SSO で名乗った人か、[閲覧](README.md#誰が呼べるか)。副作用なし。

応答 200 (`cache-control: private, no-store`): `GET /v1/shared-memories` は `memories[]` (今の版だけ、名前の順)、`GET /v1/shared-memories/:key` は `versions[]` (新しい順に 50 件)。
どちらも `key`、`revision` (整数)、`version` (中身の SHA-256)、`content`、`acceptedAt`。`siteId` と `acceptedBy` は管理者にだけ付く。

| code | status | 条件 |
|---|---|---|
| `memory_not_found` | 404 | その `key` が無い |
| `loopback_only` | 403 | 名乗りも閲覧の資格も無い |
| `nexus_proposals_unavailable` | 503 | 辞書か DB が無い |

採用した分だけが見えることは、テスト済み: `nexus_proposals_test.cpp`。

## shared-memories.remove

本人の取り下げを、管理者が代わりに行う。組織モード。[管理](README.md#誰が呼べるか)。旗が切でも使える。

副作用: その `key` の版を全部消す。元に戻せない。応答 200: `ok:true`。無ければ 404 `memory_not_found`。
送り直して 404 なら、前の要求で消えている。古い版も消えることは、テスト済み: `nexus_proposals_test.cpp`。

---

## 動いているセッションとの会話

会話の決まりと文の形は [受け口 第 9 章](../feature/nexus-cc-intake.md#9-セッションの会話-連合リンクの-chat--フレーム)。この節の口はどれも **持ち主** だけが使え、`cache-control: private, no-store` で答える。
見えない走行は、有る無しを明かさず 404 `not_found`。`HEAD` は受けない (405)。旗が切なら 503 `session_chat_disabled`。

## chat-sessions.list

自分の拠点の、終わっていない走行を並べる。副作用なし。要求は無し。

応答 200: `items[]` (観測の新しい順): `site_id`、`run_id`、`title` (第 7 章で本人が送った題。無ければ null)、`project` (null あり)、`provider`、
`state` (`active` / `idle` / `waiting` / `unknown`。15 分途絶えたら `unknown`)、`connected` (拠点がいまつながっているか)、`observed_at` (ISO 8601 か null)。

| 入力・状況 | 期待結果 |
|---|---|
| 終わった走行、他人の走行 | 出ない。テスト済み: `session_chat_test.cpp` |
| 管理者だが持ち主でない人 | 403 `owner_only`。テスト済み: `session_chat_test.cpp` |

## chat-sessions.read

| 項目 | 内容 |
|---|---|
| 目的 | 画面が、走行の文を読み続ける |
| 副作用 | 見ていなければ、Nexus へ `chat-watch` を出して見始める。読まれなくなって 30 秒で `chat-unwatch` を出し、文を捨てる |
| 同時に進める数 | 1 人 8 走行、全体 64 走行。超えたら 429 `too_many_sessions` |

要求: クエリの `after` (任意。前の応答の `cursor`)。待たずに、今ある分を返す。

応答 200 の形は [受け口 9.7](../feature/nexus-cc-intake.md#97-cc-の実装で決めた数と形)。`status` は次の 4 つ。

| `status` | 意味 | 次にすること |
|---|---|---|
| `connecting` | 見始めたか、つなぎ直した。まだ届いていない | 読み続ける |
| `live` | 流れている | 読み続ける |
| `unsupported` | 10 秒、答えが無い | 「対応していない」と見せる。遅れて届けば `live` になる |
| `closed` | `closed_reason` は `ended`・`not_found`・`not_owner`・`not_supported` か、Nexus が決めた語 | やめる。もう一度見始めるには、30 秒読まない |

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `site_offline` | 503 | 拠点がつながっていない | 読み続ける。つながれば続きから流れる |
| `too_many_sessions` | 429 | 上の数を超えた | ほかの会話を閉じて 30 秒待つ |

| 入力・状況 | 期待結果 |
|---|---|
| 見始め、差分、時間切れ、つなぎ直し | テスト済み: `session_chat_test.cpp`、`session_chat_link_test.cpp` |

## chat-sessions.send / chat-sessions.reply / chat-sessions.control

| 項目 | 内容 |
|---|---|
| 目的 | 本人が、動いているセッションへ文を送る・質問や許可に答える・止めるか終える |
| 認証と認可 | 持ち主。加えて `content-type: application/json` と、同じオリジンの画面 (`sec-fetch-site: same-origin` と、`https://<host>` の `origin`) |
| 副作用 | 拠点へフレームを 1 度だけ出す。本文は残さず、結果とハッシュだけをメモリに 10 分持つ |
| `timeoutMs` | 30000。`chat-ack` を待つ上限。過ぎると `unknown` |
| `retainMs` / `durable` / `cancel` | 600000 / `false` / `none` |
| 同時に進める数 | 1 人につき、答え待ち 20 件、控え 300 件。超えたら 429 `too_many_requests` |
| 大きさ | 64 KiB |

| 項目 | 口 | 型 | 必須 | 値域 |
|---|---|---|---|---|
| `request_id` | 全部 | 文字列 | 必須 | 英数字と `._:-`、1〜100 文字 |
| `text` | messages、replies | 文字列 | messages は必須 | 1〜8000 文字。空白だけは不可 |
| `prompt_id` | replies | 文字列 | 必須 | 1〜200 文字 |
| `choices` | replies | 整数の配列 | `text` が無ければ必須 | 0〜11 の違う数を 12 個まで |
| `action` | control | 文字列 | 必須 | `interrupt` / `end` |

チェーンの形 (今は HTTP の 202 と、[`chat-requests.get`](#chat-requestsget) の読み直しで代えている):

```text
chat-request
├─ relay                      拠点へフレームを出す
└─ delivery   after relay     Nexus がセッションへ渡し、chat-ack を返す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `relay` | - | 必須 | なし (出したことだけ) | `site-offline` (再試行可。効果なし) | 自分 | 計っていない。書き込みの列に入れるだけ |
| `delivery` | `relay` | 必須 | `result:文字列, reason:文字列か null` | `rejected` (再試行不可。`reason` に理由)、`no-answer`・`disconnected` (再試行不可。届いたかは不明) | `nexus` の `chat-send` / `chat-reply` / `chat-control` | 計っていない。上限 30 秒 |

深さは 2、単位は 3。並列は無い。`delivery` の `accepted` は「セッションへ渡した」までで、仕事の終わりではない。

応答: 初めての要求は 202 で `request_id`、`result:"pending"`。同じ `request_id` と同じ中身の再送は 200 で今の結果 ([`chat-requests.get`](#chat-requestsget) の形)。

| code | status | 条件 | 復旧 |
|---|---|---|---|
| `invalid_request` | 400 | 値域の外、知らない鍵。`detail` は欄の決まりだけで、送った文は返さない | 直して送る |
| `owner_only` | 403 | 持ち主でないか、同じオリジンの画面でない | 画面から送る |
| `unsupported_media_type` | 415 | JSON でない | - |
| `session_ended` | 409 | 走行が終わっている | 送らない |
| `request_id_reused` | 409 | 同じ `request_id` で、中身か宛先が違う | 新しい `request_id` にする |
| `site_offline` | 503 | つながっていなくて、出せなかった | 同じ `request_id` で送り直してよい |
| `too_many_requests` | 429 | 上の数を超えた | 結果を待つ |

状態: 結果が `unknown` の物を、新しい `request_id` で送り直すと二重になりうる。人が画面で確かめてから決める。Cc の再起動で控えは消え、同じ `request_id` でも初めての物として出る (Nexus が 10 分覚えて二重を防ぐ)。

| 入力・状況 | 期待結果 |
|---|---|
| 30 秒より前に `chat-ack` | `accepted` か `rejected`。テスト済み: `session_chat_test.cpp` |
| 答えが無い、途中で切れる | `unknown`。勝手に送り直さない。テスト済み: `session_chat_test.cpp` |
| 拠点の切断中 | 503。同じ `request_id` で後から送れる |

## chat-requests.get

自分が送った物の結果を読む。副作用なし。

応答 200: `request_id`、`kind` (`send` / `reply` / `control`)、`result` (`pending` / `accepted` / `rejected` / `unknown`)、`reason` (無ければ null)。
`reason` は Nexus が返した語のほか、Cc が付ける `site_offline` (出せなかった)・`no_answer` (30 秒)・`disconnected` (途中で切れた)。

`unknown` は、遅れて `chat-ack` が届けばその結果に直る。10 分を過ぎた物、他人の物、知らない `request_id` は 404 `not_found`。

| 入力・状況 | 期待結果 |
|---|---|
| 他人の `request_id` | 404。テスト済み: `session_chat_test.cpp` |
| 30 秒の後に届いた `chat-ack` | `unknown` から、その結果に変わる |
