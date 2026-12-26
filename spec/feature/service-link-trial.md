---
title: サービス間の通信の最初の試し
type: feature
id: CC-SERVICE-LINK-TRIAL
service: concordia
domain: service-chain
status: draft
---

# サービス間の通信の最初の試し

サービス間の通信 ([service-chain.md](service-chain.md)) を本番で使い始める前に、試し用の Cernere と Memoria へ、Concordia の頼む部品だけでつないで確かめる道具
`concordia-link-trial` を定める。Concordia の本体は動かさない。DB も Discord も使わない。実装は `native/tools/link_trial/`。

## 使い方

```
concordia-link-trial <設定の JSON> check          始める前と、片付けた後に、port とフォルダが空いているかを見る
concordia-link-trial <設定の JSON>                1 から 6 まで順に行う
concordia-link-trial <設定の JSON> 2 3            その番号だけを行う
```

- `check` は `ports` と `folders` だけを読むので、鍵と登録がまだ無くても使える。
- 番号ごとに `[合格]` か `[不合格]` と理由を出す。落ちても次へ進む。
- `>>>` で始まる行は、人にしてほしいこと。終わったら Enter を押す。
- Windows の実行ファイルは、GitHub の CI (native の Windows) が `concordia-link-trial-windows` として残す。中の DLL も同じフォルダに置く。
- 終わりの番号は、0 が全部合格、1 が不合格あり、2 が使い方か設定の間違い。

## 確かめること

| 番号 | すること | 合格 |
|---|---|---|
| 1 | Cernere とつなぐ | Concordia の側と、Memoria の記録の両方で、セッションが開く |
| 2 | 日記の節を HTTP の口で用意し、この通信で読む | 同じ中身を読める |
| 3 | 同じ節に、この通信で書こうとする | `MEMORIA_FORBIDDEN` で断られ、節は変わらない |
| 4 | 人が、組 (`concordia` → `memoria`) を取り消し、許し直す | 15 秒までに読めなくなり、許し直すと読める。Cernere とのセッションは切れない |
| 5 | 人が、Cernere を止めて、同じ設定で始める | 両方が自分でつなぎ直し、読める |
| 6 | 続けて読む (既定は 20 分) | 一度も落ちない。資格の期限 (15 分) を越える |

節の日付は `2000-01-01`、名前は `link-trial`。ほかの節には触らない。

## 設定

JSON のファイル。相対の場所は、このファイルから見る。知らない項目があれば始めない。

| 項目 | 必須 | 内容 |
|---|---|---|
| `cernereUrl` | 必須 | 試し用の Cernere の、サービス間の口。`wss://127.0.0.1:<port>` |
| `cernereKeys` | 必須 | Cernere の公開鍵の指紋の配列 (小文字の hex 64 桁、2 つまで)。Cernere の起動の記録に出る |
| `credentialFile` | 必須 | 試し用の Cernere に登録した `concordia` の資格のファイル。`client_id=` と `client_secret=` の 2 行 |
| `keyFile` | 必須 | `concordia` の秘密鍵 (Ed25519 の PEM) のファイル |
| `memoriaUrl` | 必須 | 試し用の Memoria の HTTP の口。`http://127.0.0.1:<port>`。5180 は受けない |
| `memoriaLog` | 必須 | 試し用の Memoria の出力を書いているファイル |
| `ports` | 任意 | 試しで使う port の全部。`check` で見る |
| `folders` | 任意 | 試しで作るフォルダの全部。同じく `check` で見る |
| `holdMinutes` | 任意 | 6 の長さ。16 から 120、既定は 20 |

- 秘密は、設定には書かず、場所だけを書く。画面にも、断るときの理由にも出さない。
- どちらの相手も、この PC の物だけを受ける。
