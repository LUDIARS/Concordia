# 編集ゲートの事実を Nexus が読む約束 (v1)

各自の Nexus が、編集ゲートと push の直前の確かめで使う事実を、Cc の C++ 版 (`native/`) から読む口。計画の決定 88。

- **Cc は事実だけを答える。** 通す・止めるの答えも、それを表す欄も無い。何を止めるかは Nexus が決める。利用者の指示 (2026-12-24、原文):「Ccは本質がループなので止めなくて、Nexusがそういう意味ではハーネスになるべき」、(2026-12-27、原文):「CcはLLM以外はワークフローエンジンなので基本的に停止を考えない」。
- **読むだけ。** どちらの口も何も書かない。Cc から Nexus へは送らない。
- **場所を出さない。** フォルダの場所・人の名前・チームの名前は応答に入らない。リポジトリは `owner/repo` の小文字で見分ける。
- Cc に前からある受け入れ条件の確かめ (PR を出すとき) と AI の予算の上限は、この口とは別で、変えていない。

## 1. 名乗り

[Nexus → Cc の観測とカードの受け口](nexus-cc-intake.md) の第 1 章と同じ。`x-concordia-site-id: <拠点 ID>` と `authorization: Bearer <トークン>`、接続元は loopback か tailnet だけ。

| 応答 | 意味 | Nexus の動き |
|---|---|---|
| 401 `unauthorized` | 未登録・失効・不一致 | 手元の写しで続け、持ち主に見せる |
| 403 `not_public`・`remote_not_allowed` | 公開側・知らない接続元 | 同じ |
| 503 `nexus_unavailable` | Cc が連合の口を立てていない | 手元の写しで続け、間を空けて試す |
| 503 `gate_facts_unavailable` | Cc に DB が無い | 同じ |
| 500 `gate_facts_unreadable` | 登録簿か設定を読めなかった。欠けた事実は返さない | 同じ |

## 2. 判定の材料 `GET /v1/nexus/gate-facts`

```json
{
  "schemaVersion": 1,
  "revision": "<中身の SHA-256、小文字の 16 進 64 桁>",
  "workflows": {
    "known": true,
    "asOf": "2026-12-27T12:00:00.000Z",
    "repositories": [
      { "origin": "ludiars/concordia", "workflow": "revisor" },
      { "origin": "ludiars/nexus", "workflow": "github" }
    ]
  },
  "projects": [
    { "code": "Cc", "project": "Concordia", "origin": "ludiars/concordia",
      "ddd": true, "contract": false, "tests": true, "ontimeTests": false, "confluxFlow": false }
  ],
  "teams": [
    { "id": "team_…", "origins": ["ludiars/pictor"], "testPolicy": "custos-unity", "worktree": "allowed", "visibility": "private" }
  ],
  "departments": [ { "id": "…", "workMode": "read-only" } ],
  "mainPushAllowlist": ["melpot"],
  "mainPushAllowlistPaths": 0,
  "strongImplModels": ["fable", "sol-ultra"]
}
```

| 欄 | 中身 |
|---|---|
| `revision` | 時刻 (`asOf`) を除いた中身の印。変わったかを比べるためだけに使う |
| `workflows` | Revisor に登録されたリポジトリの流れ。正本は Revisor で、Cc は聞かれたときに読む (続けて聞かれたら 5 秒は読み直さない) |
| `workflows.known` | Cc が Revisor の一覧を 1 度でも読めたか。`false` のとき、一覧が空でも「登録が無い」とは読まない |
| `workflows.asOf` | その一覧を読めた時刻。Revisor に届かないときは、最後に読めた一覧を、その時の時刻のまま返す。1 度も読めていなければ `null` |
| `workflow` | `revisor` / `github` / `unknown`。書いていない登録は Revisor の決まりで `revisor`。同じ remote の登録が 2 つ以上あれば `unknown`。種類は増えうるので、知らない語は `unknown` として扱う |
| `projects[]` | project code の登録簿の旗。`origin` が `null` は、remote が登録されていないか、`owner/repo` の形でない物 |
| `teams[]` | チームの設定のうち、ゲートに要る 3 つ。設定していなければ `null` |
| `departments[]` | ユースケースを使う部署だけ。廃止したユースケースの部署は出ない。`read-only` は「読むだけの用途」 |
| `mainPushAllowlist` | `main` へ直に push してよいと管理者が決めたリポジトリのフォルダの名前 |
| `mainPushAllowlistPaths` | フォルダの場所で書かれた許可の数。場所は出さない。0 でなければ、名前で書き直すと Nexus にも届く |
| `strongImplModels` | 名前にこの語を含むモデルを「強いモデル」と数える |

**ワークフローの引き方 (Nexus の側)**

1. push 先の remote を `owner/repo` の小文字に直す。
2. `repositories` にあれば、その `workflow`。
3. 無くて、`known` が `true` で、remote が github.com なら `github` (Revisor に登録していないリポジトリ)。
4. どれでもなければ `unknown`。

流れごとに push を通すか止めるかは、Nexus の設定の表で決める。Cc は表を持たない。

**呼ぶ間隔**: 始めた時と 5 分ごと。push の直前だけは、もう 1 度読んでよい (流れを変えた直後に古い写しで決めないため)。返らなければ手元の写しで決める。編集やコマンドのたびには読まない。

## 3. PR の状態 `GET /v1/nexus/pr-state?pr=<PR>`

PR を出した枝で、別の作業を始めてよいかを Nexus が決めるときの材料。

```json
{ "schemaVersion": 1, "pr": "LUDIARS/Nexus#7", "state": "merged" }
```

- `pr` は 3 つの形: Revisor の local PR の ID、`https://github.com/<owner>/<repo>/pull/<番号>`、`<owner>/<repo>#<番号>` (`#` は `%23`)。300 バイトまで、空白と制御文字は入らない。読めなければ 400 `invalid_pr`。
- `state` は `merged` (入った)・`unmerged` (まだか、取り下げた)・`unknown` (無い・読めない)。`unknown` を「入った」と読まない。
- 正本は、local PR は Revisor、GitHub の PR は Cc の PR の記録 (`pr_records`)。GitHub へは聞きに行かない。

## 4. TS 版との違い

- TS 版の `POST /v1/harness/gate` と `POST /v1/sessions/:id/push-check` は、Cc が判定して答えた。C++ 版はどちらも写さず、材料だけを渡す。
- 人が 1 回だけ push を許す Discord の承認 (`danger-command-approval.md`) も写さない。
- 編集した物の記録・作業の登録・強いモデルの解除は Nexus が持つ。Cc へは、判定の記録だけが `POST /v1/nexus/hooks` で届く。

## 5. 確かめた範囲

`native/tests/nexus_gate_facts_test.cpp`。Revisor は偽の一覧で、本物の Revisor と Nexus とはつないでいない。
