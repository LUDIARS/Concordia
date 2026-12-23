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
- 数は差分ではなく合計。同じ走行は `revision` が大きい報告で置き換え、同じか小さければ捨てる。だから同じ本文を何度送っても増えない。
- 応答: `{"ok":true,"accepted":N,"ignored":M}` (`ignored` は再送と古い報告)。
- 送る時機: 走行が終わったら 1 分以内。動いている走行は 5〜15 分ごと (15 分途絶えた走行は「動いている走行」の一覧から外れる)。使った分が無くても 1 時間に 1 度は `"runs": []` を送る (2 時間を超えて報告が無い拠点は「不明」に戻る)。
- 送り直し: 接続の失敗・429・5xx は、間を空けて (1 分から倍に、30 分まで) 同じ本文か、より新しい合計で送り直す。400 は同じ本文で送り直さず、`detail` の走行を直すか除く。401・403 は止めて持ち主に見せる。受け取られるまで、走行ごとの最後の合計を手元に残す。

配った仕事は、`task-result` の `usage` からも 1 件 1 行で残る。同じ `assignmentId` の報告があれば報告の側だけを残す (どちらが先に届いてもよい)。`task-result` に `usage` が無い仕事は「使用量の分からない仕事」と数える。

見る口 `GET /v1/nexus/usage?unit=day|week&days=N` (`days` は今日を含む日数 1〜366。既定は日 7・週 28): 管理者には全拠点と Cc 自身の AI (`ccAi`)、持ち主には自分の拠点だけ。それ以外は空。

- `total`・`periods` (日か、月曜始まりの週)・`projects`・`contracts`・`providers`・`sites`。行の無い期間は載せない。
- `sites[].state`: `reported` (2 時間以内に報告あり)・`stale` (途絶えた)・`tasks_only` (配った仕事の結果だけ)・`unreported`。報告の無い拠点の `total` は null。分かる拠点が 1 つも無ければ全体の `total` も null。
- 費用の画面の口 (`/v1/cost/overview`・`/v1/cost/timeseries`) も同じ行から作る。

## 6. まだ無いもの

- 管理者が見る残量 (Nexus の `GET /v1/quotas` を Cc が読む)。Nexus の口ができてから。
- 管制モニターの画面で答える操作 (UI は P6 以降)。今は API だけ。
