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

## 4. まだ無いもの

- カードへの持ち主の回答と、Nexus がそれを取りに来る口 (第 6 章の Cc → Nexus)。回答の操作 (持ち主の照合 T4) を管制モニターに入れる段 (P6 以降) で作る。
- 管理者が見る残量 (Nexus の `GET /v1/quotas` を Cc が読む)。Nexus の口ができてから。
