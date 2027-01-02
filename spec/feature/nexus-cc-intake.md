# Nexus → Cc の観測とカードの受け口 (v1)

[Nexus の切り出し](../plan/2026-12-14-nexus-split.md) 第 6 章の「Nexus → Cc」を、Cc の C++ 版 (`native/`) で受ける形に決めたもの。Nexus 側はこの形で送る。Cc から Nexus の AI は起動しない (この口は受けるだけ)。

## 1. 認証 (R6)

- Nexus は連合の拠点として登録した ID とトークンで名乗る (`POST /v1/federation/sites` で発行。タスクの配分で使う `/federation/ws` と同じトークン)。管理トークン・内部トークンは使わない。
- ヘッダー: `x-concordia-site-id: <拠点 ID>`、`authorization: Bearer <トークン>`。失効した拠点・未登録・不一致はどれも 401 `{"error":"unauthorized"}`。
- 接続元は loopback か tailnet だけ。トンネル由来 (公開側) の要求は 403 `not_public`。
- 連合の口 (`CONCORDIA_FEDERATION_LISTEN=1`) を立てていない Cc は 503 `nexus_unavailable`。

## 2. 観測 `POST /v1/nexus/observations`

本文 (64KB まで、知らないキーは 400):

```json
{
  "schemaVersion": 1,
  "snapshot": { "snapshotId": "s-…", "complete": true, "observedAt": "2026-12-14T10:00:00Z" },
  "observations": [
    {
      "schemaVersion": 1, "eventId": "e-…", "source": "nexus", "provider": "claude",
      "environment": "pc", "nativeSessionId": "<走行 ID>", "observedAt": "2026-12-14T10:00:00Z",
      "revision": 3, "state": "active", "lictor": "unknown",
      "projectKey": "Concordia", "taskKeys": ["…"], "prUrl": "https://github.com/…"
    }
  ]
}
```

- 項目は Cc の dots への報告 (DUET.md の観測) と同じ。`source` は `nexus`。`state` は `active / idle / waiting / ended / archived / unknown`。`environment` は `pc / cloud / unknown`。`lictor` は `unknown / connected / disconnected`。`projectKey` / `taskKeys` (3 つまで) / `prUrl` (https だけ) は任意。会話本文・ホスト名・鍵は送らない。
- 観測は 200 件まで。同じ走行 (`nativeSessionId`) は `revision` が今より小さい報告を捨てる。
- `complete: true` のとき、その拠点の観測のうち一覧に無い走行は Cc の写しから外す。
- Cc は写しをメモリにだけ持つ (再起動で消え、次の報告で戻る)。受けてから 15 分を過ぎた観測は古い印 (`stale`) を付けて見せ、24 時間で捨てる。
- 応答: `{"ok":true,"accepted":N,"ignored":M,"removed":K}`。

見る口 `GET /v1/nexus/observations`: 管理者には全拠点、持ち主 (env `CONCORDIA_NEXUS_OWNERS` で拠点と Cernere の利用者 ID を結んだ人) には自分の拠点だけ。それ以外は空 (運用モードの M7)。

## 3. カード `POST /v1/nexus/cards`

```json
{
  "schemaVersion": 1,
  "complete": true,
  "cards": [
    { "cardId": "c-…", "runId": "<走行 ID>", "kind": "human_judgment", "summary": "…",
      "humanAction": "…", "projectKey": "Concordia", "raisedAt": "2026-12-14T10:00:00Z" }
  ]
}
```

- Nexus が今開いている人の判断のカードを送る。`kind` は `human_judgment / human_action`。100 件まで。`summary` は 300 文字に切る。リンクは持たない。
- 管制カードの出所は `nexus-judgment:<拠点 ID>`、出所のキーは `cardId`、`session_id` に走行 ID を入れる。解決の正本は Nexus の走行 (CC-V5-INV-02)。
- `complete: true` のとき、その拠点の開いているカードのうち一覧に無いものを `resolved_at_source` で閉じる。
- カードの持ち主 (`owner_user_id`) は `CONCORDIA_NEXUS_OWNERS` の対応。対応が無い拠点のカードは `nexus-site:<拠点 ID>` とし、管理者だけに見せる。
- 応答: `{"ok":true,"opened":N,"refreshed":M,"closed":K}`。

## 4. カードへの持ち主の回答 (Cc → Nexus)

Cc は回答の写しを置くだけで、Nexus の AI を起動しない。Nexus がポーリングで取りに来る。

- 持ち主が答える口: `POST /v1/control/cards/:id/answer`、本文 `{"answer": "..."}` (前後の空白を除いて 1〜2000 文字、他の鍵は断る)。`content-type: application/json` でなければ 415 (Cookie だけで送れるフォームからの書き込みを受けない)。
  - 答えられるのは出所が `nexus-judgment:` で、開いているカードだけ (違えば 409 `not_nexus_card` / `card_not_open`、無ければ 404 `card_not_found`)。
  - 答えられるのはカードの持ち主本人だけ (Cernere の SSO で名乗った利用者がカードの `owner_user_id` と一致するとき)。管理者でも持ち主でなければ 403 `owner_only`。対応の無い拠点 (`nexus-site:<拠点 ID>`) のカードには誰も答えられない。
  - 1 枚のカードにつき、まだ渡していない回答は 1 件だけ。渡す前に答え直せば上書きする。応答は 201 `{"ok":true,"answer_id","answered_at"}`。
  - カードは Cc からは閉じない。Nexus が回答で走行を再開し、次のカードの報告で閉じる (出所が正本)。
- Nexus が取りに来る口: `GET /v1/nexus/answers` (第 1 章と同じ名乗り)。その拠点の、まだ渡していない回答を古い順に最大 100 件。
  - 応答: `{"schemaVersion":1,"answers":[{"answerId","cardId","answer","answeredBy","answeredAt"}]}`。`cardId` は Nexus 側のカード ID、`answeredBy` は Cernere の利用者 ID。
  - Nexus は `answeredBy` が自分の持ち主かを自分の側で照合してから走行を再開する (nexus-split 第 6 章)。
- 受け取った印: `POST /v1/nexus/answers/ack`、本文 `{"answerIds":[...]}` (最大 100 件)。その拠点の回答だけを渡し済みにする。応答 `{"ok":true,"acked":N}`。ack しなければ次の取得でまた返る。
- 回答は表 `nexus_card_answers` に残る (C++ 版で足した表。再起動しても渡し損ねない)。

## 5. 使用量 `POST /v1/nexus/usage`

Nexus が動かした仕事 1 本ごとのトークン数を Cc に集める (計画の §9)。名乗り方と接続元の決まりは第 1 章と同じ。Cc の env `CONCORDIA_NEXUS_USAGE=1` のときだけ受ける (切なら 503 `nexus_usage_disabled`)。

本文 (256KB・200 件まで):

```json
{
  "schemaVersion": 1,
  "runs": [
    {
      "runId": "<走行 ID>", "revision": 3, "assignmentId": "asg-…", "projectKey": "Concordia",
      "provider": "claude", "model": "<モデル ID>", "contract": "subscription", "outcome": "done",
      "startedAt": "2026-12-24T00:10:00Z", "usedAt": "2026-12-24T00:31:00Z",
      "inputTokens": 1200, "outputTokens": 3400, "cacheReadTokens": 90000, "cacheCreationTokens": 5000
    }
  ]
}
```

| 欄 | 要否 | 中身 |
|---|---|---|
| `runId` | 必須 | 走行 ID。観測の `nativeSessionId` と同じ値。200 文字まで |
| `revision` | 必須 | 0 以上の整数。その走行の数が変わるたびに増やす |
| `assignmentId` | Cc が配った仕事なら必須 | `task-assign` の割り当て ID。無いと、`task-result` の使用量と二重に数える |
| `projectKey` | 任意 | プロジェクトの鍵。1 行、100 バイトまで |
| `provider` | 必須 | `claude` / `codex` など。40 文字まで |
| `model` | 任意 | モデル ID。100 文字まで |
| `contract` | 必須 | `subscription` (個人契約) か `org-key` (組織キー) |
| `outcome` | 必須 | `running / done / failed / declined / unknown` |
| `startedAt` | 任意 | 始めた時刻。`usedAt` より後は断る |
| `usedAt` | 必須 | 最後にトークンを使った時刻 (時差付きの ISO 8601)。走行の分は、全部この時刻の日本時間の日に入れる。今より 1 時間を超えて先の時刻は断る |
| `inputTokens`・`outputTokens` | 必須 | 走行の始めからの合計。`inputTokens` はキャッシュを含まない入力。0 〜 1,000,000,000,000 の整数 |
| `cacheReadTokens`・`cacheCreationTokens` | 任意 | 同じく合計。無いのは「分からない」 |
| `costUsd` | 任意 | 組織キーの走行だけ (0〜100000)。個人契約で送ると断る。Cc は単価を持たない |

- `runId`・`assignmentId`・`provider`・`model` は英数字と `._:/@[]-` だけ。
- 知らない鍵は 400 で断る。契約プランの名前・残量・使用率・リセット時刻・会話の本文・題名・ホスト名は送らない。欄が無いので、送ると報告ごと断られる。
- 1 件でも形が違えば、その報告は 1 件も残さない。400 の `detail` に場所と理由が入る。
- 数は差分ではなく合計。同じ走行は `revision` が大きい報告で置き換え、同じか小さければ捨てる。だから同じ本文を何度送っても増えない。ただし `outcome` が `running` の走行は、同じ `revision` でも受けた時刻だけは新しくする (数の変わらない長い走行が「動いている走行」から外れないように)。
- 応答: `{"ok":true,"accepted":N,"ignored":M}` (`ignored` は再送と古い報告)。
- 送る時機: 走行が終わったら 1 分以内。動いている走行は 5〜15 分ごと (15 分途絶えた走行は「動いている走行」の一覧から外れる)。使った分が無くても 1 時間に 1 度は `"runs": []` を送る (2 時間を超えて報告が無い拠点は「不明」に戻る)。
- 送り直し: 接続の失敗・429・5xx は、間を空けて (1 分から倍に、30 分まで) 同じ本文か、より新しい合計で送り直す。400 は同じ本文で送り直さず、`detail` の走行を直すか除く。401・403 は止めて持ち主に見せる。受け取られるまで、走行ごとの最後の合計を手元に残す。

配った仕事は、`task-result` の `usage` からも 1 件 1 行で残る。同じ `assignmentId` の報告があれば報告の側だけを残す (どちらが先に届いてもよい)。`task-result` に `usage` が無い仕事は「使用量の分からない仕事」と数える。

見る口 `GET /v1/nexus/usage?unit=day|week&days=N` (`days` は今日を含む日数 1〜366。既定は日 7・週 28): 管理者には全拠点と Cc 自身の AI (`ccAi`)、持ち主には自分の拠点だけ。それ以外は空。

- `total`・`periods` (日か、月曜始まりの週)・`projects`・`contracts`・`providers`・`sites`。行の無い期間は載せない。
- `sites[].state`: `reported` (2 時間以内に報告あり)・`stale` (途絶えた)・`tasks_only` (配った仕事の結果だけ)・`unreported`。報告の無い拠点の `total` は null。分かる拠点が 1 つも無ければ全体の `total` も null。
- 費用の画面の口 (`/v1/cost/overview`・`/v1/cost/timeseries`) も同じ行から作る。

## 6. フックの記録 `POST /v1/nexus/hooks`

各自の Nexus のフックが何を通し、何を止めたかを Cc で見られるようにする (計画の決定 71)。直近の記録の正本は Nexus で、Cc は受けた分をためて見せるだけ。名乗り方と接続元の決まりは第 1 章と同じ。Cc の env `CONCORDIA_NEXUS_HOOK_LOG=1` のときだけ受ける (切なら 503 `nexus_hook_log_disabled`)。

本文 (256KB・500 件まで):

```json
{
  "schemaVersion": 1,
  "events": [
    {
      "eventId": "h-…", "runId": "<走行 ID>", "hook": "gate", "event": "block", "decision": "deny",
      "tool": "Bash", "reasonCode": "no-main-push", "projectKey": "Concordia",
      "occurredAt": "2026-12-24T00:31:00Z", "durationMs": 12
    }
  ]
}
```

| 欄 | 要否 | 中身 |
|---|---|---|
| `eventId` | 必須 | 記録 1 件の ID。拠点の中で 1 つ。200 文字まで (英数字と `._:/@[]-`) |
| `runId` | 必須 | 走行 ID。観測の `nativeSessionId` と同じ値 |
| `hook` | 必須 | フックの名前 (`gate`・`PreToolUse` など)。英字で始まる英数字と `_` `-`、64 文字まで |
| `event` | 必須 | `inject` (供給)・`gate` (判定)・`block` (遮断)・`start_prompt` (着手)・`override` (続行) |
| `decision` | 必須 | `allow` / `deny` / `warn` |
| `tool` | 任意 | 道具の種類 (`Bash`・`Edit` など)。`hook` と同じ字だけ |
| `reasonCode` | 任意 | 理由の決まった語 (`no-main-push` など)。英小文字で始まる英小文字・数字・`-`、64 文字まで |
| `projectKey` | 任意 | プロジェクトの鍵。1 行、100 バイトまで |
| `occurredAt` | 必須 | フックが動いた時刻 (時差付きの ISO 8601)。今より 1 時間を超えて先の時刻は断る |
| `durationMs` | 任意 | かかった時間。0 〜 86,400,000 |

- **コマンドの文・ファイルの道と中身・指示の文・理由の文章・ホスト名は送らない。** 欄が無いので、送ると報告ごと 400 で断られる。`reasonCode` は Nexus が前もって決めた一覧から選ぶ。コマンドや文章から作らない。
- 1 件でも形が違えば、その報告は 1 件も残さない。400 の `detail` に場所と理由が入る (値は入らない)。
- 同じ `eventId` は 1 度だけ残る。だから同じ本文を何度送っても増えない。1 度送った記録は直せない。
- 保存期間 (既定 30 日。`occurredAt` から数える) を過ぎた記録は受けず (`ignored`)、見せず、1 時間ごとの掃除で消す。
- 応答: `{"ok":true,"accepted":N,"ignored":M}` (`ignored` は再送と期限切れ)。
- 送る時機: `deny` は 1 分以内。それ以外は 5 分ごとにまとめて送る。記録が無ければ送らなくてよい。500 件を超えたら古い順に分ける。
- 送り直し: 第 5 章と同じ (接続の失敗・429・5xx は 1 分から倍に、30 分まで。400 は同じ本文で送り直さない。401・403 は止めて持ち主に見せる)。503 `nexus_hook_log_disabled` は 30 分おきに試し、その間の記録は手元に置く (Cc の保存期間より古い分は送らなくてよい)。

見る口 `GET /v1/harness/audit?session_id=&decision=&event=&limit=` (画面「ハーネス監査ログ」が読む。`limit` は 1〜1000、既定 100): 管理者には全拠点、持ち主には自分の拠点だけ。それ以外の人 (管理トークンの無い手元の画面を含む) には空。

- 形は TS 版と同じ `{"audit":[…],"summary":[{"decision","count"}]}`。`session_id` は走行 ID、`rule` は `reasonCode`、`created_at` は `occurredAt` (epoch ms)。集めない `action`・`repo`・`reason` は空、`detail_json` は `{}`。どの拠点の記録かは、足した欄 `site_id` に入る。

## 7. 作業の一覧 `POST /v1/nexus/work`

誰が・どのプロジェクトで・何の作業をしていて・どの状態かを Cc で見られるようにする (計画の決定 71)。名乗り方と接続元の決まりは第 1 章と同じ。Cc の env `CONCORDIA_NEXUS_WORK=1` のときだけ受ける (切なら 503 `nexus_work_disabled`)。

本文 (256KB・200 件まで):

```json
{
  "schemaVersion": 1,
  "complete": true,
  "items": [
    {
      "workId": "w-…", "revision": 4, "runId": "<走行 ID>", "projectKey": "Concordia",
      "title": "受け口のテストを足す", "state": "active",
      "startedAt": "2026-12-24T00:10:00Z", "updatedAt": "2026-12-24T00:31:00Z"
    }
  ]
}
```

| 欄 | 要否 | 中身 |
|---|---|---|
| `workId` | 必須 | 作業の ID。拠点の中で 1 つ。200 文字まで (英数字と `._:/@[]-`) |
| `revision` | 必須 | 0 以上の整数。題か状態が変わるたびに増やす |
| `runId` | 任意 | いま動かしている走行 ID。観測の `nativeSessionId` と同じ値 |
| `projectKey` | 任意 | プロジェクトの鍵。1 行、100 バイトまで |
| `title` | 必須 | 短い題。1 行、80 文字まで (超えると切らずに断る) |
| `state` | 必須 | `active` (進めている)・`waiting` (人を待っている)・`blocked` (進めない)・`done` (終わった)・`stopped` (やめた) |
| `startedAt` | 任意 | 始めた時刻。`updatedAt` より後は断る |
| `updatedAt` | 必須 | 題か状態が最後に変わった時刻。今より 1 時間を超えて先の時刻は断る |

- **会話の本文・指示の文・コマンド・枝・フォルダの場所・ホスト名は送らない。** 欄が無いので、送ると報告ごと 400 で断られる。`title` に会話の一部をそのまま入れない。タスクの題か、本人が付けた題を使う。人に見せたくない作業は送らない。
- 明らかな鍵の形 (第 8 章) を含む題は断る。
- 同じ作業は `revision` が今より小さい報告を捨てる (`ignored`)。同じ `revision` は受けた時刻だけが新しくなるので、同じ本文を何度送ってもよい。
- `complete: true` は「終わっていない作業は、これで全部」の印。一覧に無い、終わっていない作業を Cc から外す (`removed`)。`done` と `stopped` は 1 度届けば残るので、毎回入れなくてよい。
- 終わっていない作業は、15 分のあいだ報告に出てこないと「不明」(`unknown`) と見せる。最後に受けてから 14 日 (既定) で消す。失効した拠点の作業はすぐ消す。
- 応答: `{"ok":true,"accepted":N,"ignored":M,"removed":K}`。
- 送る時機: 状態が変わったら 1 分以内。変わらなくても、終わっていない作業があるあいだは 5 分ごとに `complete: true` で全部送る。起動したときにも 1 度、`complete: true` で送る (無ければ `"items": []`)。
- 送り直し: 第 5 章と同じ。送り直すときは、古い本文でなくその時点の一覧を送る。1 つの拠点からは 1 本ずつ順に送る。

見る口:

- `GET /v1/nexus/work?scope=mine` (既定): 見る人が持ち主の拠点の作業を、題まで全部。管理者でも、他人の作業はここに出ない。`{"schemaVersion":1,"scope":"mine","items":[{"siteId","workId","runId","projectKey","title","state","reportedState","startedAt","updatedAt","receivedAt"}]}`。
- `GET /v1/nexus/work?scope=org`: 既定はプロジェクトごとの件数と状態だけ。人の名前・拠点・題・時刻は、管理者にも出さない。`{"schemaVersion":1,"scope":"org","details":false,"projects":[{"projectKey","total","states":{"active","waiting","blocked","done","stopped","unknown"}}]}`。
- Cc の env `CONCORDIA_NEXUS_WORK_ORG_DETAILS=1` のときだけ、組織全体にも題と拠点の名前が出る (`details: true`、`projects[].items[]` に `siteId`・`siteName`・`ownerUserId`・`title`・`state`・`updatedAt`)。名乗っていない人には、このときも件数だけ。**点ける前に、送る側の全員へ知らせる。**
- `GET /v1/work/repos` (画面「Work」が読む): 形は TS 版と同じで、プロジェクト 1 つがリポジトリ 1 つになる。`sessions` には見せてよい作業だけが入り、足した欄 `work_counts` に全員の件数が入る。枝と worktree は集めないので空。

## 8. 辞書の更新の提案 `POST /v1/nexus/proposals`

メモリとスキルの整理は Nexus で行い、組織の辞書へ入れたい物を Cc に提案する (計画の決定 71)。受けただけでは辞書は変わらない。人が差分を見て採用すると、辞書の新しい版になる。名乗り方と接続元の決まりは第 1 章と同じ。Cc が組織モードで、env `CONCORDIA_NEXUS_PROPOSALS=1` のときだけ受ける (切なら 503 `nexus_proposals_disabled`)。

本文 (512KB まで。1 回に 1 件):

```json
{
  "schemaVersion": 1,
  "proposalId": "prop-…",
  "kind": "skill",
  "key": "deploy-checklist",
  "baseVersion": "<元にした版。新しく作るなら null>",
  "content": "# 配備の手順\n…",
  "reason": "手順 3 が今の作りと合っていない",
  "proposedAt": "2026-12-24T00:31:00Z"
}
```

メモリのときは、本人の承諾の印が要る:

```json
{
  "schemaVersion": 1, "proposalId": "prop-…", "kind": "memory", "key": "build-tips", "baseVersion": null,
  "content": "ビルドの並列は 2 までにする", "reason": "ほかの人も同じ所で止まる",
  "proposedAt": "2026-12-24T00:31:00Z", "sharedByOwner": true
}
```

| 欄 | 要否 | 中身 |
|---|---|---|
| `proposalId` | 必須 | 提案の ID。拠点の中で 1 つ。200 文字まで (英数字と `._:/@[]-`) |
| `kind` | 必須 | `skill` / `memory` / `rule` (運用ルール `/v1/rules` の本文) / `inject` |
| `key` | 必須 | 対象の名前。英数字で始まる英数字と `._-`、64 文字まで。`..` は使えない |
| `baseVersion` | 必須 | 元にした版。版は Cc が決める文字列で、中を読まない。新しく作るなら `null` (書き忘れは断る) |
| `content` | 必須 | 新しい中身の**全体** (差分ではない)。128KB まで、`rule` は 4,000 文字まで。改行は LF だけ (CR は断る) |
| `reason` | 必須 | なぜ変えるか。2,000 バイトまで |
| `proposedAt` | 必須 | 提案を作った時刻 (時差付きの ISO 8601) |
| `sharedByOwner` | `memory` だけ必須 | 本人が「組織に見せてよい」と選んだ印。`true` でなければ断る。ほかの種類に付けても断る |

- **メモリは、本人が 1 件ずつ選んで承諾した分だけを送る。** まとめて送る・既定で選んでおく・整理の AI が決めて送る、はしない。承諾の画面では、送る中身の全体を本人に見せる。
- 明らかな鍵の形を含む提案は 400 で断る: 頭の決まった API キー (`sk-`・`ghp_`・`AKIA` など)・秘密鍵の PEM・JWT・`Bearer` の後の長い値・合い言葉の入った URL・webhook の URL・`token` や `password` などの後の 20 文字以上の英数字。見つからない形の鍵もあるので、Nexus でも送る前に確かめる。
- 応答: `{"ok":true,"id":"<Cc の側の ID>","state":"pending","duplicate":false}`。同じ `proposalId` を同じ中身で送り直しても 1 件のまま (`duplicate: true`)。中身を変えるときは新しい `proposalId` にする (同じ ID で中身が違えば 409 `proposal_id_reused`)。
- 待っている提案は拠点ごとに 100 件まで (超えると 429 `too_many_pending`)。
- 送る時機: 本人が「提案する」と決めたとき。定期には送らない。送り直しは第 5 章と同じ。

元の版を知る口 `GET /v1/nexus/proposals/base?kind=skill&key=deploy-checklist`: `{"schemaVersion":1,"kind","key","connected","version","contentSha256"}`。`version` が `null` なら、まだ辞書に無い。手元の中身の SHA-256 が `contentSha256` と違えば、先に今の中身を取り込んでから提案を作る。`connected: false` の種類は、送って見てもらうことはできるが、まだ採用できない (今は無い)。

古い版への提案: 元の版が今の辞書と違えば、人の画面で「古い版への提案」と見せ、そのままは採用できない (409 `base_version_outdated`)。Nexus は今の版から作り直し、新しい `proposalId` で送る。今の辞書がもう同じ中身なら、版を増やさずに採用済みになる。

結果を取りに来る口 (Cc からは送らない):

- `GET /v1/nexus/proposals/results`: その拠点の、まだ受け取っていない結果を決まった順に 100 件まで。`{"schemaVersion":1,"results":[{"proposalId","kind","key","result","version","note","decidedBy","decidedAt"}]}`。`result` は `accepted` / `rejected`、`version` は採用でできた版 (却下は `null`)、`note` は一言か却下の理由。
- `POST /v1/nexus/proposals/results/ack`、本文 `{"proposalIds":["prop-…"]}` (100 件まで)。応答 `{"ok":true,"acked":N}`。ack しなければ次もまた返る。
- 取りに来る時機: 待っている提案があるあいだ 10 分ごと。結果は本人に見せてから ack する。採用されても、手元のファイルは本人が確かめてから入れ替える。

人が使う口 (`/v1/dictionary-proposals`):

- `GET ?state=pending|accepted|rejected|all&kind=&limit=`: 一覧。管理者には全部、拠点の持ち主には自分が出した分だけ。`outdated` (古い版への提案) と `blockedBy` (`base_version_outdated` / `dictionary_kind_unavailable`) が付く。
- `GET /:id`: 中身・今の辞書の中身・行ごとの差分 (`diff.lines[]` の `op` は `same` / `add` / `remove`)。見せてよくない提案は 404。
- `POST /:id/accept` (`{"actor","note"?}`)・`POST /:id/reject` (`{"actor","reason"}`): 管理トークンと、誰が (`actor`)。SSO で名乗った人がいれば、`actor` でなくその人の ID を残す。採用には、辞書の書き込みの旗 `CONCORDIA_ORG_WRITE=1` も要る。辞書の側の検査で断られたら 422 `dictionary_refused` で、提案は待ちのまま残る。
- 採用した後: `skill` と `inject` は配る辞書 (`nexus-cc-dictionary.md`) の次の版になり、ほかの Nexus の一覧にも出る (Cc が初めから持つ差し込みの文は `/v1/admin/inject-sources` の次の版)。どちらも `version` は中身の SHA-256 で、配る一覧の `sha256` と同じ。`rule` は `/v1/rules` の次の版として入る (無かったルールは切ったまま作る)。`memory` は `GET /v1/shared-memories`・`GET /v1/shared-memories/:key` (版の履歴) に出る。誰のメモリかは管理者にだけ見せる。
- 本人がメモリを取り下げるときは、管理者に頼む (`DELETE /v1/shared-memories/:key`、管理トークン)。古い版も全部消える。
- 決まった提案は 180 日 (既定) で消す。メモリの提案の中身は、決まった時に提案の側から消す。

## 9. セッションの会話 (連合リンクの `chat-*` フレーム)

Web の画面から、本人が自分の動いているセッションと話すための通信 (計画の決定 83)。作業の一覧 (第 7 章) とは別の口で、第 7 章の「会話の本文は集めない」は変わらない。

### 9.1 決まり

- **本人だけ。** 見るのも書くのも、その拠点の持ち主 (`CONCORDIA_NEXUS_OWNERS` で拠点と結んだ Cernere の利用者) だけ。管理者でも、他人のセッションは見えない。管理トークンとクライアントの鍵では使えない。Cc と Nexus の両方で確かめる (Nexus は `user_id` が自分の持ち主かを見る)。
- **Cc に残さない。** 本文は DB にもログにも書かない。画面を開いている間だけ Cc のメモリに置き、見る人がいなくなって 30 秒で捨てる。だから、画面を開いていない間は Nexus から本文を送らない。
- **見ているときだけ流れる。** Cc が `chat-watch` を送った走行の文だけを、`chat-unwatch` か切断まで送る。
- 正本は Nexus の側の記録。Cc は中継だけをする。
- 誰に見せるか・Cc に残すかは、9.6 の案から人が決める。決まるまでは上の形で作る。

通信は `/federation/ws` (名乗りは `hello` のまま)。1 フレームは 64KB まで。時刻は epoch ms。知らない鍵は無視する。会話を扱えない Nexus は何も答えなくてよく、Cc は 10 秒で「この Nexus は会話に対応していません」と見せる。

### 9.2 Cc → Nexus

```json
{ "type": "chat-watch", "request_id": "cw-…", "run_id": "<走行 ID>", "user_id": "<見る人>", "limit": 100 }
{ "type": "chat-unwatch", "run_id": "<走行 ID>" }
{ "type": "chat-send", "request_id": "cs-…", "run_id": "<走行 ID>", "user_id": "<書いた人>", "text": "テストも足して", "sent_at": 1798765432000 }
{ "type": "chat-reply", "request_id": "cr-…", "run_id": "<走行 ID>", "user_id": "<答えた人>", "prompt_id": "<質問か許可の ID>", "choices": [0], "text": null, "sent_at": 1798765432000 }
{ "type": "chat-control", "request_id": "cc-…", "run_id": "<走行 ID>", "user_id": "<押した人>", "action": "interrupt", "sent_at": 1798765432000 }
```

| フレーム | 働き |
|---|---|
| `chat-watch` | 流し始める。答えは `chat-snapshot` 1 組と、その後の `chat-messages`。同じ走行にもう一度届いたら、初めから送り直す。`limit` は 1〜200 |
| `chat-unwatch` | 止める。切れたときも同じ扱いにする |
| `chat-send` | セッションへ文を送る。`text` は 1〜8000 文字 |
| `chat-reply` | 質問 (`question`) か許可 (`permission`) に答える。`choices` は選んだ番号 (0 から)、`text` は自由な答え。どちらか一方は必ずある |
| `chat-control` | `interrupt` (今の応答を止める) か `end` (セッションを終える)。`end` は画面で一度確かめてから送る |

- 同じ `request_id` は 1 度だけ行う。もう一度届いたら、前と同じ `chat-ack` を返す (10 分は覚えておく)。Cc は切れて結果が分からないとき、勝手に送り直さず「届いたか分かりません」と見せる。
- `text` は本人の指示として扱ってよい。ただし Nexus の枠・上限・フックの遮断は、いつもどおり効かせる。

### 9.3 Nexus → Cc

```json
{ "type": "chat-snapshot", "request_id": "cw-…", "run_id": "<走行 ID>", "state": "active", "messages": [ … ], "more": false, "truncated": true }
{ "type": "chat-messages", "run_id": "<走行 ID>", "state": "waiting", "messages": [ … ] }
{ "type": "chat-ack", "request_id": "cs-…", "result": "accepted", "reason": null }
{ "type": "chat-closed", "run_id": "<走行 ID>", "reason": "ended" }
```

- `chat-snapshot`: 今までの文を古い順に。64KB を超えるなら分け、最後の 1 つだけ `more: false`。`truncated` は、`limit` より前の文がまだある印。
- `chat-messages`: 新しい文と、直した文。1 度に 50 件まで。続けて出る文は 0.5 秒ほどまとめて送る。
- `state` は第 2 章と同じ語 (`active` / `idle` / `waiting` / `ended` / `archived` / `unknown`)。
- `chat-ack` の `result` は `accepted` (セッションへ渡した)・`rejected` (断った)・`unknown` (渡せたか分からない)。`reason` は `not_owner`・`not_found`・`ended`・`busy`・`already_answered`・`not_supported`・`too_long` のどれか。`chat-send`・`chat-reply`・`chat-control` に必ず返す。
- `chat-closed` の `reason` は `ended`・`not_found`・`not_owner`・`not_supported`。`chat-watch` を断るときもこれで返す。

文 (`messages[]`):

```json
{
  "id": "m-…", "rev": 1, "seq": 42, "role": "assistant", "text": "テストを 3 本足しました。",
  "created_at": 1798765432000,
  "tool": { "name": "Bash", "ok": false, "summary": "ctest", "error": "1 failed" },
  "prompt": { "id": "q-…", "options": ["はい", "いいえ"], "multiple": false, "answered": false }
}
```

| 欄 | 要否 | 中身 |
|---|---|---|
| `id` | 必須 | 走行の中で 1 つ。100 文字まで |
| `rev` | 必須 | 0 以上。同じ `id` を直したら増やす (続きが伸びた・答えが済んだ)。小さい物は Cc が捨てる |
| `seq` | 必須 | 走行の中の順。直しても変えない |
| `role` | 必須 | `user`・`assistant`・`thinking`・`tool`・`task`・`question`・`permission`・`system` |
| `text` | 必須 | 16,000 文字まで。超える分は切って、終わりに「…(省略)」を付ける |
| `created_at` | 必須 | 出た時刻 |
| `tool` | `tool` だけ | 道具の名前 (64 文字)・成否・短い要約 (200 文字)・失敗の文 (1,000 文字)。成功した道具の出力は送らない |
| `prompt` | `question`・`permission` だけ | 答えるための ID と選択肢 (12 個、1 つ 200 文字まで) |

- 送る前に、鍵の形 (第 8 章) を伏せる。Cc も受けたときに同じ検査をし、見つけたら「(鍵の形があるので隠しました)」に置き換える。
- 添付のファイルと画像は、この版では送らない。「画像 (送っていません)」のように文で示す。

### 9.4 画面が呼ぶ口

| 口 | 働き |
|---|---|
| `GET /v1/chat/sessions` | 自分の拠点の走行のうち、終わっていない物 |
| `GET /v1/chat/sessions/:site/:run?after=<印>` | 文を読む。呼んでいる間だけ流れる (呼ばなくなって 90 秒で `chat-unwatch`。30 秒ごとに読む画面が、1 回抜けても続く長さ) |
| `POST /v1/chat/sessions/:site/:run/messages` | `{"request_id","text"}` |
| `POST /v1/chat/sessions/:site/:run/replies` | `{"request_id","prompt_id","choices"?,"text"?}` |
| `POST /v1/chat/sessions/:site/:run/control` | `{"request_id","action"}` |
| `GET /v1/chat/requests/:request_id` | 送った物の結果 (`pending`・`accepted`・`rejected`・`unknown`) |

どれも Cernere の SSO で名乗った本人だけ。書く口は `content-type: application/json` と、同じオリジンの画面からの要求だけを受ける。旗は `CONCORDIA_SESSION_CHAT=1` (既定は切。切の間は 503 `session_chat_disabled`)。

### 9.5 つながらないとき

- 拠点がつながっていない: 503 `site_offline`。画面は「Nexus とつながっていません」と出す。
- 途中で切れた: つながり直したら Cc が `chat-watch` を送り直す。`id` と `rev` で重なりを除く。
- Cc の再起動: メモリの文は消える。画面が次に読んだときに、また `chat-watch` から始める。

### 9.6 人が決めること (案)

| | 見られる人 | Cc に残すか | 消す時 |
|---|---|---|---|
| A (今) | 本人だけ | 残さない | 画面を閉じて 30 秒 |
| B | 本人だけ | 残す (Nexus を切っていても読める) | 7 日。本人はいつでも消せる |
| C | 本人と、本人が会話ごとに選んだ人。書けるのは本人だけ | 残さない | 見せるのをやめたとき、すぐ |

おすすめは A で始め、要るようになったら C を足す形。B は、会話に入った秘密や他人の情報が組織の機械に残るので勧めない。

### 9.7 Cc の実装で決めた数と形

フレーム:

- Cc が出すフレームには、ほかのフレームと同じ `"v": 1` が付く。受ける側は、`chat-*` だけは `v` が無くてもよい (あれば 1)。
- 1 フレームの 64KB (65,536 バイト) は、`type` などを含めた全体の大きさ。超えると WebSocket ごと切れ (1009)、タスクの配分も止まる。日本語 16,000 文字は UTF-8 で 48KB なので、JSON に `\uXXXX` で書かず、UTF-8 のまま送る。
- 文の形が違えば、その文だけを除く (フレームは受ける)。`messages` は 200 件を超えるとフレームごと断る。知らない `role` は `system`、知らない `state` は `unknown`、決まった語の形でない `reason` は `unknown` として扱う。`tool.ok` は、まだ終わっていない道具なら無くてよい (`null` で画面へ出す)。
- 長さの上限を超えた文と欄は、鍵の形を調べた後に切って「…(省略)」を付ける。`prompt.id` は 200 文字まで、選択肢は頭の 12 個だけを見せる。
- `chat-reply` で選択が無いときの `choices` は `[]`、自由な答えが無いときの `text` は `null`。`text` は 8000 文字まで。
- `chat-snapshot` は 1 つめが届いた時点で「流れている」と見せる (`more: false` を待たない)。`request_id` は照らさない。`chat-closed` の後に同じ `chat-watch` の文が届いても捨てる。
- つながり直した後の頭の文が、持っている文と重ならず、続きの `seq` でもなければ、間が抜けたと見て、画面に初めから見せ直す (`reset: true`、`truncated: true`)。`seq` は 1 ずつ増やすのがよい。

中継の上限:

| 数 | 値 |
|---|---|
| 1 走行の文 | 400 件・4MB (古い文から捨て、`truncated` を立てる) |
| 全体の量 | 64MB (いちばん大きい走行の古い文から捨てる) |
| 同時に見る走行 | 1 人 8、全体 64 (超えると 429 `too_many_sessions`) |
| 送った物の控え | 1 人 300 件を 10 分。答え待ちは 20 件まで (超えると 429 `too_many_requests`) |
| `chat-ack` を待つ長さ | 30 秒 (過ぎると `unknown`・理由 `no_answer`。遅れて届けば、その結果に直す) |

口の形:

- `GET /v1/chat/sessions` → `{"items":[{"site_id","run_id","title","project","provider","state","connected","observed_at","assistant","opened_at"}]}`。`assistant` は、9.8 で開いた会話の印で、そのときだけ `opened_at` (開いた時刻) が入る。`title` は第 7 章で本人が送った作業の題 (無ければ `null`)。観測が 15 分より古ければ `state` は `unknown`。
- `GET /v1/chat/sessions/:site/:run` → `{"status","closed_reason","state","cursor","reset","truncated","messages"}`。`status` は `connecting`・`live`・`unsupported`・`closed`。`after` の後に来た文と直った文だけを `seq` の順に返す。知らない印なら `reset: true` で全部。
- 書く口 → 202 `{"request_id","result":"pending"}`。同じ `request_id` の二度目は 200 で今の結果。中身か宛先が違えば 409 `request_id_reused`。`request_id` は英数字と `._:-` の 100 文字まで。拠点につながっていなくて出せなかった物 (503 `site_offline`) は、同じ `request_id` でもう一度送ってよい。
- 切れたときに答え待ちだった物は `unknown`・理由 `disconnected`。
- 断るとき: 503 `session_chat_disabled`・`site_offline`、403 `owner_only`、404 `not_found`、409 `session_ended`・`request_id_reused`、415 `unsupported_media_type`、400 `invalid_request` (`detail` は欄の名前だけ)、429。

### 9.8 Cc の AI との会話を開く

[Cc の AI との会話](cc-assistant-chat.md) に使うセッションを、本人の Nexus に開いてもらう。Cc は AI を呼ばない。

```json
{ "type": "chat-open", "request_id": "co-…", "user_id": "<話す人>", "purpose": "cc-assistant", "instructions": "<AI への決まり>", "access": { "token": "cca_…" }, "sent_at": 1798765432000 }
{ "type": "chat-opened", "request_id": "co-…", "result": "accepted", "reason": null, "run_id": "<走行 ID>" }
```

Nexus がすること:

- `user_id` が自分の持ち主かを確かめ、違えば `rejected`・`not_owner`。`purpose` が知らない語なら `rejected`・`not_supported`。
- 会話用のセッションを 1 つ開き、`instructions` をセッションの決まりとして渡す。使える道具は Cc の物だけにする: `concordia-mcp` を、`CONCORDIA_BASE_URL` と `CONCORDIA_ASSISTANT_TOKEN` (`access.token`) を環境変数で渡して起こす。ファイル・端末・Web の道具は渡さない。
- 資格はそのセッションの子プロセスにだけ渡し、ログ・記録・画面・ほかのセッションに出さない。セッションが終われば捨てる。
- 開けたら `accepted` と `run_id` を返す。その後は 9.1〜9.7 のとおりで、`chat-watch` が来たら文を流す。会話が終わったら、見ている人がいなくても `chat-closed` (`ended`) を 1 度送る。Cc はそれで資格を消す。
- 30 秒以内に答える。同じ `request_id` は 1 度だけ行い、もう一度届いたら前と同じ答えを返す (10 分は覚えておく)。
- 断る理由は `not_owner`・`not_supported` (この会話を扱わない・切ってある・頼みの形が違う)・`start_failed` (AI を起動できない)・`busy`。画面は語ごとに違う文を出し、知らない語なら「会話を開けませんでした」と出す。枠・上限・フックの遮断は、ほかのセッションと同じに効かせる。オートループの作業には数えない。

Cc は `accepted` で `run_id` が無い答えと、頼んでいない・ほかの拠点の `request_id` の答えを捨てる。30 秒答えが無ければ `unknown`・理由 `no_answer` とし、勝手には頼み直さない (遅れて届けば、その結果に直す)。

## 10. 承認された作業の印 (`task-assign` の `approval`)

Cc で人が承認した作業 (起動の提案・GitHub Issue) を台帳に載せるとき、`assignment` に任意の欄 `approval` が付く (計画の決定 82)。オートループの作業は台帳を通らない (第 11 章)。

```json
"approval": {
  "card_id": "<Cc の判断カードの ID>", "scope": "irreversible", "answer": "<人の返事の文。2000 文字まで>",
  "approved_by": "<返事をした人の ID。管理トークンの操作なら admin-token>", "approved_at": 1798765432000
}
```

- `scope` は `irreversible` (元に戻せない操作)・`data` (データの削除や移行)・`cost` (費用)・`public` (外への公開)・`secret` (秘密の扱い)・`product` (製品の判断)・`other`。知らない値は `other` と同じに扱う。
- `approval` が無い作業は、範囲を見た承認の返事が付いていない作業。人の権限が要るかは、受ける側が点検する。Off の間は `task-claim` を送らない (つないだままなら `capacity` を 0 にする)。
- 個人情報 (`data_class` が `personal-data`) の作業は、`approval` が無ければ個人のランナー (Nexus) へ貸し出さない。待ちの理由は `approval-required` と出る。組織の専用ランナーへは今まで通り渡す。
- `answer` には人の条件が入ることがある。作業する AI への指示に、そのまま添える。承認はその作業のその範囲だけに効き、Nexus の枠・時間切れ・使用量の上限と、フックの遮断は緩めない。
- 作業の途中で、承認に無い人の権限が要ると分かったら、走行を待ちにして第 3 章のカードを出す。

## 11. オートループ

ループは各自の Nexus が回し、Cc は状態の正本を持つ (計画の決定 87)。役割と、取れない理由の一覧は [auto-loop-cc.md](auto-loop-cc.md)。名乗り方と接続元の決まりは第 1 章と同じ。Cc の env `CONCORDIA_NEXUS_LOOP=1` のときだけ受ける (切なら 503 `nexus_loop_disabled`)。1 つの拠点からは 1 本ずつ順に送る。

ワーカー用 Cc を置いた PC では、同じ中身をワーカーの `loop` で送れる ([worker-gate.md](worker-gate.md) 第 10 章)。その時の拠点は、ワーカーのトークンが決める。

### 11.1 状況 `POST /v1/nexus/loop`

本文 (256KB まで。知らない鍵があれば報告ごと 400):

```json
{
  "schemaVersion": 1,
  "switchedOn": true, "running": true, "stampede": false,
  "scope": "owner-personal-only", "stopReasons": [],
  "projects": [{"code": "Cc", "enabled": true, "counts": {"waiting": 3, "processing": 1, "humanReply": 0, "implementedReview": 0, "failed": 0, "timedOut": 0}}],
  "categories": [{"label": "運用改善", "enabled": false, "counts": {"waiting": 0, "processing": 0, "humanReply": 0, "implementedReview": 0, "failed": 0, "timedOut": 0}}],
  "totals": {"waiting": 3, "processing": 1, "humanReply": 0, "implementedReview": 0, "failed": 0, "timedOut": 0},
  "slots": {"used": 1, "limit": 3}, "tasksState": "ready",
  "claims": ["c-1"]
}
```

| 欄 | 中身 |
|---|---|
| `switchedOn`・`running`・`stampede` | スイッチ・いま巡回しているか・スタンピード。`running` が真なら、スイッチは入で、止まっている理由は空 |
| `scope` | `all-enabled` か `owner-personal-only` |
| `stopReasons` | 止まっている理由の語。Cc が文を持つのは `switched_off`・`owner_unknown`・`scheduler_not_running`・`settings_not_approved` (ファイルでは入だが、持ち主がまだ認めていない)。ほかの語はそのまま見せる。20 件まで |
| `projects`・`categories` | 500 件・200 件まで。`code` は Cc のプロジェクトのコード、`label` は Actio のカテゴリ。6 つの件数は全部要る |
| `slots`・`tasksState` | 使っている枠と上限。Actio の写しの具合 (`loading`・`ready`・`stale`) |
| `claims` | いま持っている届け出 ID の**全部** (200 件まで)。Cc で持っているはずの作業が無ければ「結果が分からない」になる |

- 応答: `{"ok":true,"notHeld":["…"]}`。`notHeld` は、Nexus は持っていると言うが Cc では持っていない届け出。その走行を止め、持ち主に聞く。
- 送る時機: 変わったら 1 分以内。変わらなくても 5 分ごと。起動したときと、止まるときにも 1 度。OFF の間も送る。
- 作業の題・本文・会話・フォルダの場所は送らない (欄が無い)。

### 11.2 作業を取る `POST /v1/nexus/loop/claims`

始める直前に 1 件ずつ。先に 11.1 を送っておく。

```json
{"schemaVersion": 1, "claimId": "c-1", "reference": "actio:<UUID>", "code": "Cc", "taskVersion": "<SHA-256>", "check": {"rulesVersion": 1, "result": "clear"}}
```

- `claimId` は拠点の中で 1 度だけ使う ID。`taskVersion` は `[題, 本文, 優先度か null]` の JSON の SHA-256 (小文字の 16 進)。
- `check.rulesVersion` は、写している言葉の規則の版。今は 1。古ければ 400。
- `check.result` は `clear` (点検して、人の権限は要らないと決まった) か `approved` (人が承認した)。迷った・AI が使えなかった・読み切れなかった作業は `clear` にしない。
- `approved` のときは `cardId` (自分が第 3 章で出したカードの `cardId`) が要る。Cc は、その拠点のカードへの最後の返事を読み直し、承認と読めなければ断る。
- 持ち主がオートループの設定を認めていない拠点は `settings_not_approved` で断る。設定を送って、認められるまで待つ ([各自の Nexus の設定を Cc で認める](nexus-cc-settings.md))。
- 応答は 200 `{"ok":true,"granted":true,"reason":null}` か `{"ok":true,"granted":false,"reason":"held"}`。`granted` が真のときだけ始める。応答が無い・5xx なら始めずに、同じ `claimId` と中身で送り直す。

### 11.3 結果 `POST /v1/nexus/loop/results`

```json
{"schemaVersion": 1, "results": [{"claimId": "c-1", "outcome": "completed"}]}
```

- 100 件まで。`outcome` は `completed`・`already_done` (もう実装済み)・`failed`・`timed_out`・`returned` (始めずに返す)。
- 応答は `{"ok":true,"recorded":N,"notHeld":["…"]}`。送り直しても同じ答え。受け取ってから、11.1 の `claims` から外す。

## 12. まだ無いもの

- 管理者が見る残量 (Nexus の `GET /v1/quotas` を Cc が読む)。Nexus の口ができてから。
- メモリの取り下げを Nexus から送る口。今は管理者が消す。

編集ゲートと push の直前の確かめで Nexus が読む事実は [編集ゲートの事実を Nexus が読む約束](nexus-cc-gate-facts.md)。
設定を緩める変更を持ち主が認める口は [各自の Nexus の設定を Cc で認める](nexus-cc-settings.md)。
カードに答える欄と、作業の一覧・更新の提案・会話の画面は [Cc の Web の画面](cc-web-screens.md)。
