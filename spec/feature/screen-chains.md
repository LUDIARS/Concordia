---
title: 画面と CLI から、時間のかかる操作をチェーンで頼む
type: feature
id: CC-SCREEN-CHAINS
service: concordia
domain: service-chain
status: draft
---

# 画面と CLI から、時間のかかる操作をチェーンで頼む

確認の開始や PR のマージのように、終わるまで長くかかる HTTP の口を、画面と CLI が待たされずに頼めるようにする。
C++ 版 (`native/src/chain/screen_chains`) だけにあり、`CONCORDIA_SCREEN_CHAINS=1` の時だけ開く。既定は切。

運び方と封筒の形は、AIFormat の `protocol/chain-carriage.md` と `protocol/stateful-process-chain.md` が正。ここには Concordia の側で決めたことだけを書く。

## なぜ要るか

HTTP の口は、30 秒で答えられなければ `503 handler_timeout` を返す。仕事はその後も続くので、頼んだ人には結果が分からず、もう一度頼むと二度動くおそれがある。

## 口

| 口 | すること |
|---|---|
| 下の表の口に、本文へ `ctx` を足して送る | チェーンとして始め、1 秒までに封筒を返す。`ctx` は `chain` (新しい UUID)、`call` (`1`)、`unitLimit` (`256`) |
| `GET /api/chains/{chain}/{call}?afterSeq=N` | 続きを読む。2 秒以上空けて繰り返す |
| `POST /api/chains/{chain}/{call}/cancel` | 取り消せる操作は無いので、動いている間は `409 CHAIN_CANCEL_UNSUPPORTED`。終わった後なら `200` で、もう終わっていることを返す |
| `GET /ws/chains` (WebSocket) | `chain.read` を送ると、続きが `chain.push` で届く |

`ctx` の無い要求は、どの口も今までと同じに動く。

チェーンで頼める口と期限の正本は `native/src/interfaces/slow_operations.cpp`。確認の開始、OK、NG、PR の提出とマージ、Issue の作業の承認とやり直し、
チームの役職の付け外しとカード、プロジェクトの登録と登録テストの追加、バグバウンティの判定、再審、タスクの作り直しの 15 個。

## 答えの読み方

一つの操作が一つの単位で、中身は今の口がそのまま行う。根の `data` は、`status` (今の口の状態コード) と `answer` (今の口の本文)。

| 今の口の答え | 根 |
|---|---|
| 2xx | `succeeded` |
| 4xx | `failed`、`refused`、`effect` は `none` |
| 503 `busy` | `failed`、`busy`、やり直してよい |
| ほかの 5xx、途中の失敗 | `failed`、`failed`、`effect` は `unknown` |

- 続いているマージ (`202` と `pending: true`) は `succeeded` になる。マージの結果は、今と同じに、終わってから知らせが届く。
- 整数でない数は 10 進の文字列で運ぶ。本文が 700 KiB を超えたら、`answer` の代わりに `tooLarge: true` を入れる。
- 確認の操作は、チェーンで頼まれても、確認の列で一つずつ動かす。ほかは同時に 6 個まで動かし、64 個まで待たせる。

## 権限と持ち主

- 入口の確かめは今と同じ。管理トークンの要る口は、仕事を始める前に `CHAIN_UNAUTHENTICATED` か `CHAIN_FORBIDDEN` で断る。残りの確かめは、今の口が行う。
- 続きは、始めた人にだけ見せる。公開側は SSO の人、クライアントの鍵で来た道具はその鍵ごと。違えば、無いチェーンと同じ `404` を返す。
- 公開側でない loopback で、鍵も無い要求は、互いのチェーンを読める。
- WebSocket は、公開側からはつながせない。人の証明が途中で切れたことを、つないだ後に知れないため。公開側の画面は `GET` を繰り返す。

## 控え

表 `screen_chains` に、要求の要約値と状態だけを書く。本文、答え、トークンは書かない。終わって 1 時間で消す。

- 同じ `chain` で送り直しても、仕事は一度だけ動く。中身の違う要求なら `CHAIN_CONFLICT`。
- 再起動の後は、答えの中身は返せない。終わっていれば `410`、途中だったものは `failed` (`interrupted`)。どちらも二度は動かない。

## CLI と MCP

`concordia-cli` と `concordia-mcp` は、上の口を呼ぶ時、先に `GET /api/chains/…` で Concordia がチェーンを受けるかを確かめる。
受けるなら、チェーンで頼み、終わるまで 2 秒おきに読み直して、一度に答えたときと同じ形で出す。受けなければ今までどおり頼む。
始める要求の答えを失ったら、同じ番号で送り直す。1 分のあいだ続きを受け取れなければ「結果が分からない」とする。

## まだしていないこと

- React の画面 (`web/`) は、今の口のまま。画面を作り直すときに、この口を使う。
- 続いているマージの終わりを、同じチェーンで返すこと。
