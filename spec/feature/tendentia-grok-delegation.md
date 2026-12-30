---
id: CC-TENDENTIA-GROK
domain: agent-delegation
status: draft
---

# Tendentia の Grok 委託 <a id="SPEC-TENDENTIA-GROK-DELEGATION"></a>

> 所属ドメイン: [`agent-delegation`](../domains/agent-delegation.domain.json)

Tendentia (持ち主のトレンド解析) が、決めた 8 つの調べものだけを Concordia の委託で Grok に頼む。
決定: K.M. さん 2026-12-25「1」(個人プロダクトの一覧に Tendentia だけを名指しで足し、なりすましの確認も付ける)。
関所の全体は [personal-contract-auto-stop](personal-contract-auto-stop.md)。

## 委託名

| 委託名 | 仕事 |
|---|---|
| `grok-trend-daily` | 24 分野の朝の話題 |
| `grok-trend-audience-daily` | 層ごとの話題 |
| `grok-trend-calendar` | 先 2 週間の予定 |
| `grok-trend-profile-words` | 名乗り方の言葉 |
| `grok-trend-cause-samples` | 理由の見本 |
| `grok-trend-context` | 話題の理由と背景 |
| `grok-trend-population` | 層と母数の手がかり |
| `grok-trend-miss-review` | 外れた予測の調べ直し |

名前の正本は `src/personal-contract/tendentia-grok.ts`、本文は `src/delegation/tendentia-grok/templates.ts`。

## 受付 (`POST /v1/delegation/invoke`)

- ヘッダー `x-concordia-tendentia-caller` が `CONCORDIA_TENDENTIA_TOKEN` と一致した要求だけを、Tendentia からの要求として扱う。未設定なら全て断る。違う値なら、ふつうの要求としても扱わずに断る。
- body の `triggered_by` は確かめに使わない。
- 受ける欄は `call_name`・`args`・`cwd`・`spawn` (true)・`request_key` (`tendentia:` で始まる)・`triggered_by` だけ。ほかの欄や親のセッションのヘッダーがあれば断る。
- Tendentia の側も、同じ名前の env `CONCORDIA_TENDENTIA_TOKEN` で同じ値を受け取る。名前か値がずれると、要求は全て断られる。
- 起点は `self-automation` のまま。他人や組織が起点の要求は、一致していても断る。

```json
{
  "call_name": "grok-trend-context",
  "args": { "topic": "…", "from": "…", "to": "…", "save_path": "<cwd の中の、まだ無い .json の絶対パス>" },
  "spawn": true,
  "cwd": "<実在するフォルダの絶対パス>",
  "request_key": "tendentia:T-6:<話題>:<日付>:<何回目か>",
  "triggered_by": "tendentia"
}
```

| 応答 | 意味 |
|---|---|
| 403 `tendentia_caller_rejected` | トークンが違う、または Concordia に設定が無い |
| 403 `tendentia_call_not_allowed` | 8 つ以外の委託名 |
| 400 `tendentia_field_not_allowed` / `tendentia_spawn_required` / `tendentia_request_key_required` | 要求の形が違う |
| 400 `tendentia_unknown_arg:*` / `tendentia_invalid_arg:*` | 知らない入力、改行などの制御文字、長すぎる入力、範囲外の件数 (1〜50) |
| 400 `tendentia_cwd_required` / `tendentia_save_path_*` | 保存先が `cwd` の外、`.json` でない、既にある、フォルダが無い |
| 400 `tendentia_template_modified` | 登録済みのひな形がコードの定義と違う (画面で変えた本文では無人で動かさない) |
| 409 `request_key_in_use` | 同じキーが別の委託名で使われている |
| 409 `request_in_progress` | 同じキーの要求を起動している途中。少し待って同じキーで送り直すと、その run が返る |

## 同じ `request_key` の送り直し <a id="SPEC-TENDENTIA-GROK-RESEND"></a>

一度受け付けた (200 が返った) 要求と同じ `request_key` で送り直すと、Grok を起こさずに、その run の今の状態を返す。
Tendentia は、失敗や完了をこの送り直しで知る。

- 応答は 200 で、`reused: true`。状態は `run.status`、失敗の理由は `run.error`。最初の応答の状態も `run.status` に入る。
- もう変わらない状態のとき `terminal` が `true` になる。最初の応答には `terminal` が無い。

| `run.status` | 意味 | `terminal` |
|---|---|---|
| `queued` | 順番待ち (`run.queue_position` が待ち順) | `false` |
| `launching`・`spawned`・`running` | 起こしている途中、または動いている | `false` |
| `completed` | `save_path` に結果がある (Tendentia が `completed` で閉じたときは、閉じた印だけ) | `true` |
| `failed` | 動いたが失敗した、または `failed` で閉じた | `true` |
| `spawn_failed` | 起こせなかった。開始時刻は `null` のまま | `true` |

- 終わった run も、同じキーでは起こし直さない。やり直すときは、キーの「何回目か」を変える。
- 照合に使うのは `request_key` と `call_name` だけ。送り直しの `args` や `cwd` が最初と違っていても、最初の run を返す。
- 最初の要求が 400 で断られていれば run は無いので、同じキーでも新しい要求として扱う。

## 起動

- 8 つの委託だけ、画面も子セッションも作らず、公式の Grok CLI を `-p` と `--output-format json` で 1 回動かす。ほかの Grok の委託の起動は変えない。
- 引数の正本は `src/delegation/tendentia-grok/command.ts`。Web と X の検索だけを使わせ、端末・ファイル・子エージェント・MCP の道具は渡さない。
- env は必要な名前だけを渡す。`XAI_API_KEY` を渡さないので、本人の CLI のログインで動く。
- 作業フォルダは、ワークスペースの外の空のフォルダ。
- Grok は返事に JSON だけを書く。Concordia が JSON のオブジェクトであることを確かめ、書き終えてから `save_path` の名前を付ける。中身の採否は Tendentia が決める。

## 終わり方

| きっかけ | run |
|---|---|
| 返事を保存できた | `completed` |
| CLI の失敗、JSON でない、保存できない | `failed` (理由は `error`)。自動のやり直しや、別の鍵への切り替えはしない |
| Tendentia が `POST /v1/knowledge-flow/runs/complete` で閉じた | 送られた結果。起こした側が自分の Grok を止める |
| 動き始めて 20 分 | `failed` (`grok_time_limit`) |
| 途中で Concordia が再起動し、動き始めて 30 分たった | `failed` (`grok_supervisor_lost`) |

- 動き始めた時刻は `GET /v1/knowledge-flow/runs/started` が返す。待ち行列にいる間は `null`。
- この 2 つの口も、Tendentia の run には同じトークンが要る (無ければ 403 `tendentia_caller_required`)。

## 不変条件

| ID | 内容 | 確かめ |
|---|---|---|
| CC-TGROK-INV-01 | 個人プロダクトとして通る委託は、`tendentia-grok` の 8 つの委託名だけ。Gen5 の名前は委託では通らない | `src/personal-contract/launch-origin.test.ts` |
| CC-TGROK-INV-02 | トークンの無い要求は、`triggered_by` が何でも、無人では Grok を動かせない | `tests/tendentia-grok-delegation.test.ts` |
| CC-TGROK-INV-03 | トークンがあっても、8 つ以外の委託・上書き・追加の指示・親のセッションは受けない | 同上 |
| CC-TGROK-INV-04 | Concordia が書くのは `cwd` の中の新しい `.json` だけ。既にあるファイルを変えない | 同上 |
| CC-TGROK-INV-05 | 止めるのは、起こした側が自分で持つ子プロセスだけ | 同上 |
| CC-TGROK-INV-06 | 同じ `request_key` は、run がどの状態でも Grok を二重に起こさず、今の状態を返す | 同上 |

## まだ確かめていないこと

Grok CLI の引数は、公式の案内に合わせて書いた。実物の CLI で、引数が通ること、X の検索が使えること、端末とファイルの道具が使えないことを確かめてから動かす。

C++ 版の Concordia には委託の起動が無い。C++ 版へ切り替える前に、同じ関所と起動の形を、委託を受け持つ側に用意する。
