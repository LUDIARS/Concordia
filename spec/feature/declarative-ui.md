---
id: CC-DECLARATIVE-UI
title: 宣言的UI の画面 (Cc 自身の画面。C++ 版)
type: feature
service: concordia
domain: declarative-ui
status: draft
---

# 宣言的UI の画面 (Cc 自身の画面。C++ 版)

> 所属ドメイン: [`declarative-ui`](../domains/declarative-ui.domain.json)。書式は AIFormat の [`FORMAT_SCREEN.md`](https://github.com/LUDIARS/AIFormat/blob/main/FORMAT_SCREEN.md)、操作の表は [cc-interfaces](cc-interfaces.md)、個人の画面は [custom-frontend](custom-frontend.md)

もとの決定は 2027-01-01 の「フロントエンドは宣言的UIでフォーマット化してカスタマイズフロントエンドにする」「Ccも宣言的UIでやる」「シーンとパーツで宣言分ける」「基本的にはパーツの組み合わせを自由にできるようにする」「各シーンを定義し、シーン内での必須パーツを宣言/定義する。これは推奨ワークフロー」と、2026-12-30 の「旧Nodeへの新規機能移植」の禁止である。

## 1. 境目

| 層 | 持つ物 |
|---|---|
| 標準の宣言 (`native/ui/*.json`) | シーンの並び、必須パーツ、見せる項目、行う操作。個人の画面は、ここから写して変える |
| レンダラ (`native/ui/web/`) | 宣言を検査して描く。AIFormat の見本の写しで、Cc だけの直しは入れない |
| 画面の口 (`/ui/v1/…`) | 読む物をまとめる、変わった物だけを返す、同じ操作を 1 回だけにする |
| 元の口 (`/v1/…`) | データ、許可、人の確かめ。今までと変わらない |

今ある画面 (TypeScript の SPA と、C++ が HTML を返す画面) はそのまま残る。置き換えと撤去は、ここでは決めない。

## 2. 不変条件

| ID | 守る事 |
|---|---|
| CC-UI-INV-01 | 画面の口は許可を足さない。来た人の見え方と見出しのまま元の口へ渡し、行えるかどうかは元の口が決める |
| CC-UI-INV-02 | 同じオリジンの画面から来た要求だけを受ける。道具の鍵と Cc の AI の資格が付いた要求は、どの頼みも断る |
| CC-UI-INV-03 | 人の操作 (human) を行えるのはこの口だけ。個人の画面の口は、今までどおり名前を送っても断る |
| CC-UI-INV-04 | 同じ人の同じ `requestId` は 1 回しか行わない。結果の分からない物は、自動でやり直さない |
| CC-UI-INV-05 | 画面は判断を推し量らない。カードに答えられるかは、一覧の `answer` の欄が言う |
| CC-UI-INV-06 | 標準のシーンは必須パーツを書き、全部そろえる。欠ければテストが落ちる |

## 3. 操作の一覧

`native/ui/concordia.operations.json` が、宣言から使える操作の全部である。操作の表 (`interfaces/catalog`) と、個人の画面だけの `workflows.*` から作り、手で直さない。表を変えた時は、次で書き直す。ずれはテスト (`concordia.declarative_ui.operations`) が落とす。

```sh
CONCORDIA_UPDATE_UI=1 <ビルド先>/…/concordia_test_declarative_ui_operations
```

個人の画面の登録と承認も表に載せた (`fronts.*`・`connections.*`・`drafts.*`)。どれも「画面からだけ」の操作なので、CLI、MCP、道具の鍵、Cc の AI、個人の画面からは使えない。

## 4. 画面の口

形と語は [`cc-front/1`](custom-frontend.md#5-api-と通信-契約-cc-front1) と同じで、違う所だけを書く。

| 口 | 違い |
|---|---|
| `POST /ui/v1/connect` | `{contract, page?}`。答えに `humans` (人の操作) が付く。資格は、ふだんのログイン (cookie) か、手元の要求の信用 |
| `POST /ui/v1/sync` | 同じ。断りが文の時は、`error` を `refused` にして、文を `message` に入れる |
| `POST /ui/v1/act` | `read` でない操作の全部。`human` も行える |
| `POST /ui/v1/close` | 同じ |
| 知らせ (WebSocket) | 無い。30 秒ごとに `sync` で読む。操作の後はすぐ読む |

- 接続と、行った操作の控えは、メモリに 1 時間持つ。Cc を再起動すると消え、画面は自動でつなぎ直す。再起動の前に「届いたか分からない」と出た操作は、画面で結果を確かめてから行う。
- 読んだ物の写しは持たない。元の口の答えを毎回読み、中身の印だけで、変わったかを見る。
- 確認の操作 (`confirms.*`) は、今ある口と同じ確認の列で順に動く。

## 5. カードに答えられるか

`GET /v1/control/cards` の 1 件ごとに `answer` を付ける。決まりは、答えを受ける口と同じで、見ている人によって変わる。

| `kind` | いつ | ほかの欄 |
|---|---|---|
| `text` | Nexus のカードを、持ち主本人が見ている | `who` |
| `options` | 棚卸しのカードを、管理者が見ている | `who`・`options` (`label` と、あれば `confirm`) |
| `none` | 上のどちらでもない。閉じたカードも | `why` |

## 6. 設定

| 設定 | 意味 |
|---|---|
| `CONCORDIA_DECLARATIVE_UI` | `1` で `/ui` を開く。既定は切で、切なら何も変わらない。`1`・`0` 以外は起動しない |

DB の表は足さない。戻す時は設定を外す。

## 7. 画面を足す・変える

1. `native/ui/` にパーツとシーンを書き、`control.app.json` の `scenes` に足す。要る操作が無ければ、先に操作の表へ足す。
2. シーンに `needs` (必須パーツと、何のために要るか) を書く。
3. `node native/ui/web/check.mjs native/ui --own` を通す。
4. レンダラを直す時は、AIFormat の `examples/screen/` を先に直し、写す。

## 8. 残る事

- 今ある画面の置き換え。シーンは判断カード、カード 1 件、イベントログ、セッション、ループ、個人の画面の承認の 6 つだけである。
- 手元の画面 (公開ホストでない http) では、管理トークンを入れる所が無い。管理トークンの要る操作は断られるので、公開ホストでログインした画面から行う。
- 変わった時にすぐ届く知らせ。
- 個人の画面が、標準の宣言を Cc から受け取る口。それまではリポから写す。
