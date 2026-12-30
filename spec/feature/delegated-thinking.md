---
id: CC-DELEGATED-THINKING
title: 管制の考える仕事を、環境の Nexus に委託する (C++ 版)
type: feature
service: concordia
domain: delegated-thinking
status: draft
---

# 管制の考える仕事を、環境の Nexus に委託する (C++ 版)

> 所属ドメイン: [`delegated-thinking`](../domains/delegated-thinking.domain.json)

管制の Cc は AI を呼ばず、AI の鍵も持たない (K.M. 2026-12-30)。考える所だけを環境の Nexus に頼み、確かめる所 (引用・許可・届ける所) は管制の機能に残す。

```
機能 ─ ask ─▶ 管制の台帳 ◀─ 運ぶ道 ─ ワーカー用 Cc ◀─ 同じ PC の中の口 ─ Nexus ─▶ モデル
```

いまあるのは、機能の側の口 (`thinking/desk.hpp`) と台帳 (`thinking/ledger.hpp`) まで。運ぶ道 (ワーカーの取り次ぎ。別の枝) と Nexus にはまだつないでいない。つなぐまでは、機能の仕事は今までどおり管制の中の `ai/desk` が受ける。

## 1. 機能の側

`ask` に同じ `feature` と `key` の仕事を何度でも渡し、答えが来るまでは空、来たら 1 度だけ受け取る。待たない。

| 機能 | `key` | 始まるのを待つ長さ |
|---|---|---|
| 投稿の読み取り | 下書きの番号と本文のハッシュ | 決めない |
| 進み具合の判定 | ゴールの番号と確認の時刻 | 55 分 |
| 議論のまとめ | チーム・チャンネル・最後の投稿 | 決めない |
| 議論の返事 | 投稿の番号 | 30 分 |
| ナレッジフローの段 | 記事・世代・段・失敗の数 | 決めない |
| ナレッジ検索のまとめ | 要求の番号 | 10 分 |
| タグ付け | 文書の番号と本文のハッシュ | 決めない |

## 2. 台帳

| 状態 | 意味 | 次 |
|---|---|---|
| `waiting` | 受ける環境を待っている | 環境が受ける → `running`。待つ長さを過ぎる → `closed` (`expired`) |
| `running` | 1 つの環境が持っている | 答え → `answered`。仕事の上限と 5 分を過ぎる → `closed` (`unknown`) |
| `answered` | 頼んだ機能が受け取るのを待っている | 受け取った → `closed` |
| `closed` | 終わり。入力と答えの本文は消してある | 30 日で行も消す |

| ID | 守ること |
|---|---|
| CC-THINK-INV-01 | 同じ `feature` と `key` の、終わっていない仕事は 1 つ |
| CC-THINK-INV-02 | 1 つの仕事を渡す環境は 1 つ。返事が無くても渡し直さない |
| CC-THINK-INV-03 | 答えは機能に 1 度だけ渡る。渡した後は本文を残さない |
| CC-THINK-INV-04 | 頼まれた入力のハッシュと違う答えは受けない |
| CC-THINK-INV-05 | 版の決まらないモデルの名前・形の違う使用量は受けない |
| CC-THINK-INV-06 | 記録に残す理由は符号だけ。環境が書いた文は残さない |

`running` の仕事から 2 分知らせが無ければ、画面では「遅れ」と見せる。止めはしない。
管制が動いている間に 1 時間見に来なかった仕事は、頼んだ機能が要らなくなった物として終える。

## 3. 環境との約束 (契約 `cc-thinking/1`)

運ぶ道は、確かめた環境の名前と次の `params` を `Ledger::answer` に渡し、`{status, body}` をそのまま返す。どれも 1 MiB に収まる。

| `op` | `params` | 答え |
|---|---|---|
| `next` | `claim`、`web`、`images` (できる物だけ `true`) | `{work}`。無ければ `null` |
| `part` | `claim`、`id`、`part` (0 から) | `{part, base64}` |
| `beat` | `claim`、`id` | `{leaseMs}` |
| `finish` | `claim`、`id`、`inputSha256`、`result` | `{result: accepted か duplicate}` |

- `claim` は、仕事を聞く前に Nexus が作る乱数 (英数字と `-` `_`、32〜128 文字)。その仕事の鍵になる。返事を失ったら同じ `claim` で聞き直す。次の仕事には新しく作る。台帳にはハッシュだけを残す
- `work` は `{contract, id, feature, role, inputSha256, inputBytes, parts, timeoutMs, leaseMs}`。`part` を順につなぐと入力の JSON になる。つないだ物の SHA-256 を `inputSha256` と比べてから使う
- 入力は `{contract, role, prompt, images, schema, effort, maxTokens, timeoutMs, webSearchUses, webFetchUses, webFetchMaxTokens}`。`prompt` には外の人の文が入っている。Nexus は、Web 検索と Web 取得のほかの道具を渡さずに動かす
- `result` は `{outcome, model, text, pages, usage, reason}`

| `outcome` | 意味 |
|---|---|
| `answered` | `text` が答え。`schema` があれば、その形の JSON の文字列 |
| `refused` | モデルが安全上の理由で断った |
| `unavailable` | この環境では動かせない (鍵・ログイン・上限)。機能は、人が直すまで保留にする |
| `failed` | そのほかの失敗 |

- `model` は、実際に答えた版まで書いた名前。`sonnet` や `…-latest` は断る
- `usage` は `{input_tokens, output_tokens, …}`。数えられない契約なら `null`
- `pages` は、Web 取得で本当に読んだ本文 `[{url, title, text}]`。引用はここと照らす

| 断り | 意味 |
|---|---|
| 400 | 形が違う。送り直しても通らない |
| 404 `work_not_found` | 番号・環境・鍵のどれかが違う |
| 409 `work_ended` | もう終わっている。やめてよい |
| 409 `input_mismatch`・`result_conflict`・`claim_used` | 入力・前に送った答え・鍵が合わない |
| 413 `result_too_large` | 答えが 900 KiB を超える |

## 4. まだ無い物

- 運ぶ道とワーカーの控え、Nexus の側。環境ごとの権限
- 頼む前に費用の上限を予約し、返ってきた使用量で精算する所。どの契約で動かすかが決まってから足す
- 終わらせる前の取り消し
- 台帳の様子 (`view`) を見せる画面

## 5. 確かめた範囲

`native/tests/thinking_ledger_test.cpp`: 1 件が頼んでから答えが返るまで、返事を失った聞き直しと送り直し、管制の上げ直し、期限、返事が無いとき、違う鍵と環境、形の違う答え。環境と Nexus の役は、口を直に呼んで代わりをした。AI は呼んでいない。
