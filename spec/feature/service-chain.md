---
title: サービス間の通信で Excubitor に操作を頼む
type: feature
id: CC-SERVICE-CHAIN
service: concordia
domain: service-chain
status: draft
---

# サービス間の通信で Excubitor に操作を頼む

確認 (`/confirm`)、checkout の前進での配備、`/ex-run`、`/ex-reboot` が、サービスの起動、停止、再起動を Excubitor に頼む時の、
新しい運び方を定める。C++ 版 (`native/src/chain/`) だけにあり、既定では閉じている。閉じている間は、今の
`POST /api/v1/services/:code/control` を使う。

正本は次のとおりで、ここには Concordia の側で決めたことだけを書く。

| 物 | 正本 |
|---|---|
| 接続、フレーム、相互認証 | AIFormat `protocol/service-transport.md`。実装は Celeritas |
| `Execute` の形、`origin`、識別、エラー | AIFormat `protocol/service-operations.md` (版 2) |
| 封筒、`ReadChain` | AIFormat `protocol/stateful-process-chain.md` |
| `service.start`、`service.restart`、`service.stop` の引数、単位、結果 | Excubitor `spec/interface/service-control.md` |
| 受け口の番号、宣言、断り方 | Excubitor `spec/interface/service-execute.md` |
| 相手の一覧、要求の資格 | Cernere `spec/interface/service-link.md`。確かめる処理は Portus の `ServiceTrust` と `ServiceSession` |

## 変わること

| | 今の HTTP の口 | 新しい運び方 |
|---|---|---|
| 長いビルド | 答えが来るまで一つの HTTP の要求で待つ | 1 秒で受付が返り、終わりは push で届く |
| 使えるようになったか | 確認だけが、死活の記録を 150 秒まで読む | Excubitor が死活を確かめてから成功と答える。Concordia は成功の答えだけで決める |
| 途中で Concordia が再起動した | 結果が分からない | 控えから続きを受け取り、残りの段も行って、結果を知らせる |
| 同じ操作の二度目 | 送り直すと二度動きうる | 同じ仕事の同じ段は、一度しか頼まない |
| ビルド | Excubitor がもう一度する | Concordia がビルドした時は `build: never` を渡す |

## 仕事と段

一回の確認、配備、コマンドを一つの仕事 (`run`) とし、サービスを動かす一手ずつを段 (`step`) とする。
チェーンの番号は `run`、`call` は `1.1` から順に取る。`1` は Concordia の根で、Excubitor には渡さない。

| 仕事 | `by` と `entry` | 段 |
|---|---|---|
| 確認の開始 | `person`、`confirm` | `stop-main` → `start-develop`。戻す時は `undo-develop` → `restore-main`、main 版を止められなければ `keep-main` |
| 確認の OK | `person`、`confirm` | `stop-develop` → `start-main` |
| 確認の NG | `person`、`confirm` | `undo-develop` → `restore-main` |
| `/ex-run`、`/ex-reboot` | `person`、`ex-run` か `ex-reboot` | `target-1` から、部品の順に |
| checkout の前進での配備 | `service`、`checkout-deploy` | `restart` |

- `idem` は `<run>.<step>`。受け付けられた後に何もしないまま終わった物を頼み直す時は、`<run>.<step>.2` から順に新しい番号を付ける。
- `inputHash` は、AIFormat の決まりの項目を
  `{ tenant, project, requester, subject, run, step, pin, args }` の map にし、`requester` は `concordia`、`subject` は `service` とする。
- `tenant` と `project` は設定の値。Excubitor の宣言 (`declRev`、`revision`、`waitMs`、`timeoutMs`) は `Describe` で受け取り、
  `PIN_MISMATCH` の時だけ取り直して、一度だけ頼み直す。
- 受け付ける期限 (`acceptBy`) は 30 秒。完了の期限 (`deadline`) は、宣言の `timeoutMs` に 30 秒を足した時刻。

## 答えの読み方

| Excubitor の答え | Concordia の扱い |
|---|---|
| `succeeded` | できた。`unchanged` (もう動いている、もう止まっている) も同じ |
| 効果が `unknown` の失敗 (`interrupted`、`timed_out` など)、契約に合わない結果 | 分からない。成功と読まない |
| `effect` が `none` で再試行できる失敗 (`service-busy`、`daily-update-active`、`supervisor-unavailable` など) | 何も始まっていない。10 秒おきに、新しい `idem` と `kick` で頼み直す。30 分まで |
| `effect` が `none` で、監督役の版が古い (`supervisor-outdated`) | 始まっていない |
| ほかの `failed` | できなかった。失敗した単位の名前と、ビルドの出力の末尾を人に見せる |
| `BUSY`、`UNAVAILABLE` | 受け付けられていないことを `ReadChain` で確かめ、10 秒おきに、新しい `kick` と `previousKick` で頼み直す。30 分まで |
| ほかのエラー | 始まっていない。理由だけを人に見せ、相手の `message` は載せない |
| 応答が無い、途中で切れた | `Execute` を送り直さず、`ReadChain` で続きを受け取る |
| `ReadChain` に `CHAIN_NOT_FOUND` | 受け付ける期限までは、まだ届いていないだけかもしれないので待つ。過ぎたら、始まっていない |

確認の状態は次のように決める。どれも、頼んだ操作の終わりが決まってから判断する。

- develop 版が `failed` なら `failed`。始まっていない時と分からない時は、版の側が悪いとは言えないので `pending` に戻す。どちらも main 版に戻す。
- main 版が止まったと確かめられなければ、develop 版を起動しない。Excubitor の一覧で止まっていると読めれば進む。

## 控えと再起動

DB (`CONCORDIA_DB_PATH`) に、C++ 版だけの表を二つ足す。資格は書かない。

| 表 | 中身 |
|---|---|
| `chain_runs` | 仕事。種類、続けるのに要る値、始めた時刻、終わった時刻 |
| `chain_operations` | 頼んだ `Execute`。送った本文、期限、最後に受け取った封筒の写し、結論 |

- 頼む前に書き、受け取った封筒は、次の段へ進む前に書く。
- Concordia を止める時は、待っている物をその場で抜け、確認の台帳も配備の結果も動かさない。人には「起動し直した後に続ける」と答える。
- 起動した時に、終わっていない仕事を、確認、配備、コマンドのそれぞれの列の先頭で続ける。終わった段は控えの結論を使う。
- 続きの結果は、確認は管制チャンネル、`/ex-run` と `/ex-reboot` は打たれたチャンネル、配備は今と同じ所へ出す。
- 何も頼まないうちに止まった確認は続けない。サービスは動いていないので、もう一度出してもらう。
- 終わって 30 日過ぎた仕事は、起動の時に消す。

## 設定

`native/src/chain/link_config.hpp` に一覧がある。`CONCORDIA_SERVICE_LINK=1` で開き、足りない値や合わない値があれば起動しない。

- 秘密鍵は Ed25519 で、環境変数で受け取り、読んだら消す。証明書は起動のたびにその鍵から作り、配らない。
- 設定に書く相手の鍵は、Cernere の指紋だけ。二つまで書ける (鍵を替える間のため)。

## 相手の確かめ方

- 起動すると、Cernere とのセッションを開き、つないでよい相手の一覧を受け取り続ける。Excubitor の鍵は、この一覧で確かめる。
- 一覧で認めていない相手とは話さない。一覧が変わったら、張ってある接続もその場で見直す。
- 要求の資格 (`serviceAuth`) は、呼ぶ前に、その相手宛ての物を Cernere から受け取る (15 分)。受け取れない間は要求を送らず、始まっていないと答える。
- Cernere とのセッションが切れている間も、最後の一覧と、期限の内の資格で続ける。
- 接続で名乗る名前は `concordia`、相手は `excubitor`。Cernere の登録の名前 (`storage_slug`) と同じにする。

## まだしていないこと

- Concordia が受ける側の操作は無く、待ち受けない。
- 今の HTTP の口は、消さずに並べて残す。
