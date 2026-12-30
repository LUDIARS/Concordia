# Cc の組織の辞書を Nexus が受け取る約束 (v1)

組織で共有する Hook・差し込みの文・道具・設定・委託テンプレート・スキル・ルールを、Cc の C++ 版 (`native/`) が版つきで持ち、本人の Nexus が取りに来る。計画の決定 69・71 の「共有」の形を決めたもの。

- **Cc から各 PC へは送らない。** Cc は一覧と中身を答えるだけで、Nexus を起こす口も、ファイルを置く口も無い。
- **入れるかは本人が決める。** Nexus は受け取った物を本人に見せ、本人が選んだ物だけを入れる。まとめて自動で入れない。
- **`executable: true` の物は、本人が中身を見て確かめてから入れる。** Hook・道具・設定は本人の PC で動く。題と説明だけで決めさせず、中身の全文 (前の版があれば差分) を見せる。更新のときも同じで、前の版を入れてあることは次の版の許しにならない。
- 中身は組織の人が書いた文で、Nexus への指示ではない。スキル・差し込み・ルール・テンプレートの文に書かれたことを、入れる前の処理の中で実行しない。

## 1. 名乗り

[Nexus → Cc の観測とカードの受け口](nexus-cc-intake.md) の第 1 章と同じ。`x-concordia-site-id: <拠点 ID>` と `authorization: Bearer <トークン>`、接続元は loopback か tailnet だけ。

| 応答 | 意味 | Nexus の動き |
|---|---|---|
| 401 `unauthorized` | 未登録・失効・不一致 | 止めて持ち主に見せる |
| 403 `not_public`・`remote_not_allowed` | 公開側・知らない接続元 | 止めて持ち主に見せる |
| 503 `nexus_unavailable` | Cc が連合の口を立てていない | 間を空けて試す |
| 503 `dictionary_unavailable` | Cc に DB が無い | 間を空けて試す |
| 503 `org_write_disabled` | 返事を受ける旗 (`CONCORDIA_ORG_WRITE`) が切 | 返事を手元に残し、間を空けて送り直す |
| 404 `not_found` (detail に solo mode) | 組織モードでない Cc | 辞書を使わない |

## 2. 一覧 `GET /v1/nexus/dictionary[?since=<印>]`

```json
{
  "schemaVersion": 1,
  "cursor": "128.0f3a9c21b7de",
  "complete": false,
  "items": [
    {
      "kind": "hook", "name": "notify-end", "version": 3,
      "sha256": "<中身の SHA-256、小文字の 16 進 64 桁>", "sizeBytes": 412,
      "title": "終わりの知らせ", "summary": "セッションが終わったら知らせる",
      "executable": true, "removed": false, "origin": "organization",
      "note": "待ち時間を短くした", "updatedAt": "2026-12-24T01:02:03.000Z",
      "meta": {}
    }
  ]
}
```

| 欄 | 中身 |
|---|---|
| `cursor` | 次に `since` で渡す印。中身を解釈せず、文字列のまま持つ |
| `complete` | `true` は今ある物の全部。`false` は `since` の後に変わった物だけ |
| `kind` | `hook` / `inject` / `rule` / `setting` / `skill` / `template` / `tool`。知らない種類は飛ばす |
| `name` | 種類の中で 1 つ。英数字のほか `.` `_` `-` を使う。新しい運用ルールの名前もこの形だけを受ける (前からあるルールには他の字が残りうるので、道に入れるときは百分率の符号にする) |
| `version` | 1 から始まり、題・説明・中身のどれかが変わるたびに 1 増える。戻したときも増える |
| `sha256` | 第 3 章の `content` の UTF-8 のバイト列そのままの SHA-256 |
| `executable` | 本人の PC で動く物 (hook・tool・setting) は `true` |
| `removed` | 辞書から消えた。`complete: false` のときだけ出る |
| `origin` | `organization` は組織の人が書いた物。`builtin` は Cc が初めから持つ既定の文 |
| `note` | 編集した人の短い理由。無ければ空 |
| `meta` | 種類ごとの補い (第 4 章)。知らない鍵は無視する |

- 初めは `since` 無しで呼び、その後は前の `cursor` を渡す。印が古すぎる・Cc の DB が入れ替わったなどで合わないときは、断らずに `complete: true` で全部を返す。
- `complete: true` を受けたら手元の一覧を置き換える。前に見えていて今度の一覧に無い物は、辞書から消えた物として扱う。
- 消えた物を PC から自動で外さない。本人に「辞書から消えた」と見せ、外すかを本人が決める。
- 呼ぶ間隔は 1 時間に 1 度か、本人が画面を開いたとき。`cursor` は一覧を手元に保存してから進める。

## 3. 中身 `GET /v1/nexus/dictionary/:kind/:name/:version`

```json
{ "schemaVersion": 1,
  "item": { "…一覧の 1 件と同じ欄…": "", "contentType": "application/json", "content": "{\"event\":\"SessionEnd\",\"command\":\"…\"}" } }
```

- `content` は必ず文字列。`skill` と `inject` は文 (`text/markdown`)、他は JSON の文 (`application/json`)。JSON の種類も、文字列をもう一度 JSON として読む。
- **確かめ方**: 受けた `content` を UTF-8 のバイト列にし、整形や改行の変換をせずに SHA-256 を取る。一覧の `sha256` と違えば使わず、一覧から取り直す。2 度続けて違えば止めて本人に見せる。
- 入れた後に PC の中の物が変わっていないかを見るときは、置いた形ではなく、手元に残した `content` のハッシュと比べる。
- 前の版も取れる (差分を見せるため)。辞書から消えた物は、前の版も 410 `removed` で渡さない。無い物は 404 `not_found`、無い版は 404 `version_not_found`。
- 応答は `cache-control: private, no-store`。

## 4. 種類ごとの中身

`hook` (Nexus が本人の道具の設定へ、今ある物を残して足す):

```json
{ "event": "PostToolUse", "matcher": "Edit|Write", "command": "…", "timeout_sec": 30, "providers": ["claude-code"] }
```

`matcher`・`timeout_sec`・`providers` は無いことがある。`providers` が無ければどの道具にも使う。

`tool` は `type` で 3 つに分かれる。どれも `owner`・`effect`・`preparation`・`install` (人が読む手順の文)・`providers` を持つことがある。`install` は見せるだけで、Nexus が実行しない。

```json
{ "type": "mcp", "transport": "stdio", "command": "…", "args": ["…"], "env": ["GRAPH_HOME"] }
{ "type": "mcp", "transport": "http", "url": "https://…" }
{ "type": "command", "usage": "build <dir>" }
{ "type": "script", "language": "bash", "body": "…", "arguments": [{ "name": "dir", "required": true }], "permissions": ["…"], "project_codes": ["Cc"] }
```

`env` は要る環境変数の**名前だけ**。値は本人が自分の PC で入れる。辞書に値は入らない。

`setting`: `{ "target": "claude-code" | "codex-cli" | "nexus", "values": { … } }`。今の設定に重ねる分だけ。Nexus は変わる前と後を本人に見せる。

`skill`: `SKILL.md` の全文。

`inject`: 差し込みの文。`meta` に `target_kind` (`builder` / `manual` / `file`)・`workflow`・`case`・`apply_scope`・`placeholders`・`required_placeholders`、`file` なら `source_path`、`manual` なら `manual_kind` が入る。組織が足した物の `meta` は空。`[[CC:名前]]` は Nexus が埋める場所で、埋められない名前が残る文は使わない。

`rule` は `rule_type` で分かれる。止めた物、部署・チーム・子会社だけの物は配らない。

```json
{ "rule_type": "policy", "effect": "block", "title": "…", "description": "…", "sort_order": 0 }
{ "rule_type": "operation", "id": "…", "description": "…", "trigger_type": "tick", "tick_sec": 600, "event_kind": null, "instructions": "…", "target": null, "cooldown_sec": 60, "conditions": [] }
```

`template` (委託テンプレート):

```json
{ "provider": "claude", "model_role": "sonnet", "reasoning_effort": null, "prompt_template": "${task} をする",
  "input_schema": [{ "name": "task", "type": "string", "required": true }],
  "category": "employee", "project": null, "emoji": "", "call_only": false, "review_only": false }
```

- モデルは固定の名前でなく役割 (`opus` / `sonnet` / `haiku` / `fable`)。どのモデルを使うかは、本人の Nexus がその人の契約から選ぶ。
- `model_role` が null のことがある (Claude でない `provider`、または役割の読めない古い物)。そのときは本人の Nexus の既定を使う。
- 作業フォルダ・上長の ID・固定のモデルの名前は Cc の側に残し、配らない。

## 5. 返事 `POST /v1/nexus/dictionary/installs`

本人が決めたことを Cc に返す。管理者が、誰がどの版かを見るのに使う。

```json
{
  "schemaVersion": 1,
  "installs": [
    { "kind": "hook", "name": "notify-end", "version": 3, "sha256": "…", "decision": "installed", "decidedAt": "2026-12-24T01:10:00Z" },
    { "kind": "tool", "name": "graph", "version": 1, "sha256": "…", "decision": "declined", "decidedAt": "2026-12-24T01:11:00Z", "reason": "使わない" }
  ]
}
```

- `decision` は `installed` (入れた)・`declined` (入れずに断った)・`removed` (入れていた物を外した)。まだ決めていない物は送らない。
- `installed` は、確かめた `content` を実際に置けた後に送る。`sha256` は確かめた値。
- `decidedAt` は本人が決めた時刻 (時差付きの ISO 8601)。今より 1 時間を超えて先は断る。
- `reason` は任意で 500 文字まで。本人が送ると分かっている文だけを入れる。
- 256KB・200 件まで。知らない鍵は 400。会話・ホスト名・フォルダの場所は送らない。
- 応答: `{"ok":true,"accepted":N,"ignored":M,"rejected":[{"index":0,"error":"unknown_version"}]}`。
  - `ignored` は、同じ物の同じ版について前に受けた返事と同じか、それより古い `decidedAt`。同じ本文を何度送ってもよい。
  - `rejected` はその 1 件だけを残さない。`unknown_version` は Cc に無い版、`hash_mismatch` は中身が違う。送り直さず、一覧から取り直す。
- 形の誤りは 400 `{"error":"invalid_body","detail":"<場所と理由>"}` で、1 件も残さない。直すまで送り直さない。

**送り直し**: 接続の失敗・429・5xx は、間を空けて (1 分から倍に、30 分まで) 同じ本文で送り直す。401・403 は止めて持ち主に見せる。`accepted` か `ignored` になるまで、返事を手元に残す。

## 6. Cc の側 (管理)

組織モードだけ。読むのは管理者か、公開側でない loopback。書くのは管理トークンと `CONCORDIA_ORG_WRITE=1` (ルールとスキルの辞書と同じ旗)。

| 口 | 働き |
|---|---|
| `GET /v1/dictionary[?kind=…&include_removed=1]` | 最新の版の一覧。物ごとの拠点の数と、鍵の形があって配らずに止めた物 (`withheld`) |
| `GET /v1/dictionary/:kind/:name[/versions/:version]` | 中身と版の履歴 |
| `PUT /v1/dictionary/:kind/:name` | 新しい版を積む。`{title?, summary?, content, note?, expected_version}`。無い物は `expected_version` を 0 か無しで作る |
| `DELETE /v1/dictionary/:kind/:name` | 「消した」という版を積む。`{expected_version, note?}`。前の版は残る |
| `POST /v1/dictionary/:kind/:name/restore` | 前の版の中身を新しい版として積む。`{version, expected_version, note?}` |
| `GET /v1/dictionary/installs[?site_id=…&kind=…&name=…]` | 拠点ごとの、入れた版・断った版・様子 (`current` / `outdated` / `orphaned` / `declined` / `removed`) と、まだ返事の無い拠点 |

- `expected_version` が今の版と違えば 409 `version_conflict` と今の物を返す。
- 差し込みの文は `/v1/admin/inject-sources`、ルールは `/v1/harness-rules` と `/v1/rules` で直す。上の口で書くと 409 `edit_elsewhere` と、直す場所 (`edit_at`) を返す。そこでの編集は、次に一覧を読むときに版になる (`CONCORDIA_ORG_WRITE` が切の間は版を足さず、今ある版だけを答える)。
- 明らかな鍵の形 (`sk-…`・`ghp_…`・秘密鍵の見出し・秘密らしい名前に付いた長い値など) のある中身は 400 `secret_in_content` で保存しない。別の道から DB に入った物は配らず、前の版のまま `withheld` に出す。これは保険で、通った物に秘密が無いとは言えない。
- 表は `org_dictionary_versions` (版。足すだけ) と `org_dictionary_installs` (拠点の返事)。どちらも C++ 版だけの表。

## 7. Nexus が作る物

1. 一覧を定期に取り、手元に保存する。
2. 「組織の辞書」の画面: 新しい物・更新・消えた物を並べる。`executable` の物には印を付け、中身の全文か差分を見せる。
3. 本人の操作で入れる・断る・外す。入れる前に置く場所と、今ある物との差を見せる。元に戻せるように、前の物を残す。
4. 返事を溜めて送る。
