---
title: サービス間の通信で Excubitor と Revisor に仕事を頼み、Actio・Genius・Memoria を呼び、委託を受ける
type: feature
id: CC-SERVICE-CHAIN
service: concordia
domain: service-chain
status: draft
---

# サービス間の通信で Excubitor と Revisor に仕事を頼み、Actio・Genius・Memoria を呼び、委託を受ける

確認 (`/confirm`)、checkout の前進での配備、`/ex-run`、`/ex-reboot` が、サービスの起動、停止、再起動を Excubitor に頼む時の、
新しい運び方を定める。C++ 版 (`native/src/chain/`) だけにあり、既定では閉じている。閉じている間は、今の
`POST /api/v1/services/:code/control` を使う。
local PR のマージ、提出、審査のやり直しを Revisor に頼む所は、[Revisor に頼む仕事](#revisor-に頼む仕事) に、
AWS、Colab、Revisor のビルドを Excubitor に頼む所は、[計算の仕事](#計算の仕事) に、
各環境のワーカーからの取り次ぎは [session-run-relay](session-run-relay.md) に、
一度だけ答える操作は [Actio・Genius・Memoria を呼ぶ](#actiogeniusmemoria-を呼ぶ) に、ほかのサービスから委託を受ける所は、最後の [受ける委託](#受ける委託) に書く。

正本は次のとおりで、ここには Concordia の側で決めたことだけを書く。

| 物 | 正本 |
|---|---|
| 接続、フレーム、相互認証 | AIFormat `protocol/service-transport.md`。実装は Celeritas |
| `Execute` の形、`origin`、識別、エラー | AIFormat `protocol/service-operations.md` (版 2) |
| 封筒、`ReadChain` | AIFormat `protocol/stateful-process-chain.md` |
| `service.start`、`service.restart`、`service.stop` の引数、単位、結果 | Excubitor `spec/interface/service-control.md` |
| 受け口の番号、宣言、断り方 | Excubitor `spec/interface/service-execute.md` |
| `aws.*`、`colab.peer.job.*`、`revisor-build.dispatch`、`site.file.read` | Excubitor `spec/interface/` の `service-link.md`、`aws-compute.md`、`colab.md`、`operations.md` |
| `local-pr.submit`、`local-pr.review`、`local-pr.merge` | Revisor `spec/interface/local-pr.md` |
| Actio、Genius、Memoria の操作、断り方 | それぞれのリポの `spec/interface/service-link.md` |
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
- 相手が計画して止まる時は、つなげるまで間を置いて `ReadChain` で続きを聞く。
- Concordia を止める時は、待っている物をその場で抜け、確認の台帳も配備の結果も動かさない。人には「起動し直した後に続ける」と答える。
  接続は、受けた要求に答え終えるのを 1 秒まで待ってから閉じる。
- 起動した時に、終わっていない仕事を、確認、配備、コマンドのそれぞれの列の先頭で続ける。終わった段は控えの結論を使う。
- 続きの結果は、確認は管制チャンネル、`/ex-run` と `/ex-reboot` は打たれたチャンネル、配備は今と同じ所へ出す。
- 何も頼まないうちに止まった確認は続けない。サービスは動いていないので、もう一度出してもらう。
- 終わって 30 日過ぎた仕事は、起動の時に消す。

## 設定

`native/src/chain/link_config.hpp` に一覧がある。`CONCORDIA_SERVICE_LINK=1` で開き、足りない値や合わない値があれば起動しない。

- 秘密鍵は Ed25519 で、環境変数で受け取り、読んだら消す。証明書は起動のたびにその鍵から作り、配らない。
- 設定に書く相手の鍵は、Cernere の指紋だけ。二つまで書ける (鍵を替える間のため)。

## 相手の確かめ方

- 起動すると、Cernere とのセッションを開き、つないでよい相手の一覧を受け取り続ける。Excubitor と Revisor の鍵は、この一覧で確かめる。
- 一覧で認めていない相手とは話さない。一覧が変わったら、張ってある接続もその場で見直す。
- 要求の資格 (`serviceAuth`) は、呼ぶ前に、その相手宛ての物を Cernere から受け取る (15 分)。受け取れない間は要求を送らず、始まっていないと答える。
- Cernere とのセッションが切れている間も、最後の一覧と、期限の内の資格で続ける。
- 通信の版は `ludiars-service/4`。相手も同じ版でなければつながらない。同じ PC の相手とは OS の管 (名前付きパイプか AF_UNIX) でつなぎ、共有メモリは使わない。
- 接続で名乗る名前は `concordia`、相手は `excubitor`、`revisor`、`actio`、`genius`。Cernere の登録の名前 (`storage_slug`) と同じにする。

## Revisor に頼む仕事

`CONCORDIA_SERVICE_LINK=1` に加えて `CONCORDIA_SERVICE_LINK_REVISOR=1` の時だけ、次の三つを新しい運び方で頼む。
一覧、詳細、取り下げ、優先の枠への切り替えは、今の HTTP の口のまま。

| 操作 | 頼む時 | 人への答え |
|---|---|---|
| `local-pr.merge` | マージの口 (`POST /v1/prs/local/:id/merge`) とテスト候補のボタン | 20 秒までに終われば、今と同じ答え。続いていれば、続いていると答え、終わってから結果を知らせる |
| `local-pr.submit` | 提出 | 受け付けて番号が決まったら答える (60 秒まで)。審査の終わりは待たない |
| `local-pr.review` | 差し戻しの後の再提出 | 受け付けたら答える |

- 一回の頼みを一つの仕事とし、段は `ask` だけ。控えは同じ表に書く。`ctx` は `chain`、`call`、`unitLimit`、`waitMs`、`deadline`。
- マージは、押した時に読んだ head を `headSha` に入れる。その後に中身が変わっていれば、Revisor が断る。
- 三つとも、同じ番号の要求を Revisor が二度動かさない。応答を受け取れなければ `ReadChain` で確かめ、無いと返ったら、30 秒までは同じ要求を同じ番号で送り直す。
- 同じ PR のマージが続いている間にもう一度頼まれたら、新しく頼まず、続いている物を一緒に待つ。
- 失敗の理由は、失敗した単位の `error.kind` か、断りの番号で読み、HTTP の口と同じ理由の名前にする。相手の文は人に見せない。
- 期限、取消、再起動での中断、`effect` が `unknown` の失敗は「結果が分からない」。頼みが届いていないと分かる時だけ、マージは走っていないと言う。
- 続いているマージの口の答えは `202` で、本文は `merged: false`、`pending: true`、`local_pr_id`、`detail`。
- 遅れて終わったマージの結果は、ボタンの受付が残っているスレッドへ書き、できなかったのなら受付を戻す。その投稿が無ければ、管制チャンネルに出す。
- 起動した時に、終わっていない仕事の続きを受け取る。前の回で待っていた人にも、同じ所で知らせる。
- 審査の終わりを受け取ったら、テスト候補の一覧を読み直す。審査の結果の知らせは、今と同じく Revisor から届く物を使う。

## 計算の仕事

`CONCORDIA_SERVICE_LINK=1` に加えて `CONCORDIA_SERVICE_LINK_COMPUTE=1` の時だけ、次の仕事を Excubitor に頼む口 (`native/src/excubitor/compute.hpp`) を開く。
Excubitor は同じ PC の `concordia` からだけ受けるので、`CONCORDIA_SERVICE_LINK_EXCUBITOR_URL` を書いた時は起動しない。
Cernere の登録では、`concordia` に `compute:control` が要る。

| 仕事 | 頼む操作 | 受け付けられたと答える時 | 終わり |
|---|---|---|---|
| AWS の runner を起動する | `aws.job.submit` | 台帳に予約できた (`reserve`)。`operationId` を返す | 起動を確かめた所。その後は `aws.job.read` で読む |
| 別の拠点の Colab で動かす | `colab.peer.job.submit` | 拠点が受け付けた (`accept`)。`id` を返す | 成果を集め、解放を確かめた所 |
| 別の OS で Revisor のビルドをする | `revisor-build.dispatch` | チェーンを受けた | 結果を Revisor に渡した所。`verdict` を返す |

- 頼んだ人が待つのは、受け付けられるまで (60 秒まで)。終わりは、別に一度だけ渡す。Concordia が途中で再起動しても、控えから続きを受け取って渡す。
- 受け付けられなかった理由は、Excubitor の語 (`target-busy`、`launch_disabled` など) のまま、頼んだ人へ返す。
- Excubitor が途中で再起動すると、仕事は続くがチェーンは切れる。その時は、同じ仕事の番号 (`job_id`、`idempotencyKey`、`requestId`) のまま新しいチェーンで聞き直す。
  Excubitor はその番号の仕事で答えるので、二度は動かない。聞き直すのは 5 秒おきに 20 回まで。
- 一度受け付けられた後で、期限、答えの消失、聞き直しの断りで終わった時は「結果が分からない」。失敗とは言わない。別の番号で頼み直さない。
- 進んでいる仕事と同じ番号で同じ中身をもう一度頼まれたら、新しく頼まず、同じ答えを返す。中身が違えば断る。
- AWS の一覧、照会、停止と、Colab の照会、停止、成果の一覧は、その場で答えを待つ。Colab の成果は 512 KiB ずつ受け取り、大きさと SHA-256 が合った時だけ渡す (1 件 16 MiB まで)。
- C++ 版には、この仕事を使う機能 (クラウドでの作業、OS 別のビルドの受付) がまだ無い。それを移すまで、終わりはログに出るだけになる。TS 版は今の HTTP の口を使い続ける。

## Actio・Genius・Memoria を呼ぶ

一度だけ答える操作で、今の HTTP の口と同じ中身を頼む。チェーンではないので、控えは持たない。

**Actio** は、`CONCORDIA_SERVICE_LINK=1` に加えて `CONCORDIA_SERVICE_LINK_ACTIO=1` の時だけ、この通信で呼ぶ。

- 対象は、PC の持ち主としての要求と、サービスとしての読み取り ([下の節](#公開モードの-actio-をサービスとして読む))。PC の持ち主としての要求は、自分、チーム、プロジェクト、タスクの一覧、詳細、作成、更新と、種類の一覧。毎回、持ち主とチームの leader かを確かめるのも同じ。
- 次の要求は、この通信では伝えられないので、今の HTTP の口のまま頼む。
  - トークンで名乗る要求
  - だれの指示かを付ける書き込み (`x-actio-acting-for`)
  - 対になる操作が無い要求と、整数でない数の入った本文
- 失敗は HTTP の口と同じ名前に読み替える。読み取りは一度だけやり直し、書き込みは送り直さない。答えの無かった書き込みは「結果が分からない」。
- 一回の答えは 1 MiB まで。大きすぎると断られた一覧は、件数を 4 分の 1 にして同じ所から読み直す。続きは今までどおり `nextCursor` で読む。
- 通信がつながらない時に、HTTP の口へ切り替えることはしない。
- Excubitor には Actio の居場所を聞かない。Actio は同じ PC からだけ受ける。
- Cernere の登録では、`concordia` に `actio-team:read`、`actio-task:read`、`actio-task:write` が要る。サービスとして読むだけなら `actio-task:read` で足りる。

### 公開モードの Actio をサービスとして読む

公開モード (`ACTIO_LOCAL_MODE=0`) の Actio は、この通信で来たサービスを PC の持ち主として扱わない。サービス自身 (`service:concordia`) として、
Actio の管理者に足されたチームのタスクだけを見せ、書き込みと、自分・チーム・プロジェクトの一覧は断る (Actio の `spec/interface/service-link.md`)。
この Actio は、`CONCORDIA_ACTIO_TASK_BINDINGS` に `authMode: "service"` の紐付けを書いて読む。

```json
[{ "repoPath": "E:/work/Example", "project": "Example", "projectId": "Example",
   "authMode": "service", "ownerId": "service:concordia", "teamId": "<Actio のチームの ID>" }]
```

- `ownerId` は `service:concordia` だけ、`teamId` は必須。`tokenEnv` と `subsidiaryId` は書けない。`loopback` の紐付けとは混ぜられない。違えば起動しない。
- Actio の登録からプロジェクトを見つけることはできない。読むプロジェクトは、全部ここに書く。
- 一覧は `scope=all` と `team_id` で頼む。タスクの持ち主はチームの人なので、持ち主では絞らず、プロジェクトとチームの一致で確かめる。チームの無いタスクは範囲の外。
- 相手は通信の鍵で確かめてあるので、持ち主とチームの leader は確かめない。通信が開いていなければ失敗にし、HTTP の口へは回さない。
- 書き込みは、送る前に `actio_read_only` (403) の失敗にする。朝の棚卸しは分類だけを載せ、整理案と確認の行を作らない。Gen5 の採用は再試行しない。
- 要る準備は、Cernere の `concordia` への `actio-task:read` と、Actio のチームへの `service:concordia` の追加 (`role` は `member`)。足されていないチームを読むと `actio_request_rejected` になる。チームから外せば、次の要求から読めない。

**Genius** は、参考意見の検索 (`card.search`) だけ。`Runtime::card_search()` を `ana::GeniusAdvisor` に渡すと、発見と生存確認をせずにこの通信で探す。
百万分率の点 (`scorePpm`) は 0〜1 に戻して、今と同じ読み方をする。
断りと切断は「意見なし」にする。参考意見は、まだどの画面からも使っていないので、設定は置いていない。

**Memoria** は、`CONCORDIA_SERVICE_LINK=1` に加えて `CONCORDIA_SERVICE_LINK_MEMORIA=1` の時だけ、この通信で呼ぶ。

| 使う所 | 今の HTTP の口 | 操作 | 待つ時間 |
|---|---|---|---|
| 日のまとめがあるかを見る | `GET /api/diary/{date}/sections/concordia-daily-goal` | `diary.section.read` | 15 秒 |
| 日のまとめを書く | `PUT /api/diary/{date}/sections/concordia-daily-goal` | `diary.section.put` | 15 秒 |
| 日のまとめのノートを作る | `POST /api/notes/from-text` | `note.import.text` | 15 秒 |
| 採用した記事を登録する | `PUT /api/ai/articles/imports/{key}` | `ai.article.import` | 10 秒 |

- 断りは HTTP の口と同じ status に読み替える。混んでいる、中の失敗、Tabula が答えない時は 5xx と同じ「分からない」になり、今までどおり後で送り直す。
- ノートの場所は path だけで返るので、`CONCORDIA_MEMORIA_URL` を付けて、HTTP の口と同じ URL にする。
- どの操作も、送り直して二つにならない。日記は日付、ノートは日付の入った鍵、記事は登録の鍵で一つに決まる。
- 資格とヘッダーを除いて 960 KiB を超える要求は、1 つの要求で送れる大きさ (1 MiB) に入らないので、今の HTTP の口で送る。
- 通信がつながらない時に、HTTP の口へ切り替えることはしない。次の送り直しまで待つ。
- 受けるのは同じ PC の Memoria だけ。`CONCORDIA_MEMORIA_URL` が別の PC を指していれば起動しない。
- Cernere の登録では、`concordia` に `diary:read`、`diary:write`、`note:write`、`article:write` が要る。
- LINE への中継は対になる操作が無いので、今の HTTP の口のまま。

## 受ける委託

`CONCORDIA_SERVICE_LINK=1` に加えて `CONCORDIA_SERVICE_LINK_DELEGATION=1` の時だけ、待ち受ける。
操作の形は [ほかのサービスからの委託](../interface/delegation-service.md) が正。持ち主の承認を待つ提案にするので、
`CONCORDIA_LAUNCH_PROPOSALS=1` と `CONCORDIA_FEDERATION_LISTEN=1` も要る。どちらかが無ければ起動しない。

- 接続の相手は、Cernere の一覧にある鍵だけ。要求ごとに資格を確かめ、その後で、登録された権限を見る。
- 利用者の証明の付いた要求は断る。受ける操作が無いため。
- 委託の記録と状態は `native/src/delegation/` が持ち、通信の側は要求の形を確かめて渡すだけにする。
- 見守りのチェーンは DB に残さない。止まれば消え、呼んだ側が同じ番号で見守り直す。
- 止める時は、待ち受けを先に閉じ、その後で委託の窓口を閉じる。

DB に、C++ 版だけの表を二つ足す。

| 表 | 中身 |
|---|---|
| `service_delegations` | 頼んだサービス、鍵、要求の要約値、提案の番号、最後に見せた状態。依頼の本文は書かない |
| `federation_tasks` | 連合のタスク台帳の行。依頼文は、もう渡さない行からは消す。終わって 30 日で行も消す |

`federation_tasks` は、委託を受けない時も使う。渡す前と、結果を受け取ったと答える前に書く。書けない間は、渡さず、受け取ったとも答えない。
再起動の後、貸し出し中だった行は、受け手がつなぎ直すのを貸し出し 1 回分 (5 分) だけ待つ。

## 相手側の受け口と Cernere 登録の現在地

2027-01-02 に各リポの main で再検証した状態。登録の宣言 (組・権限・手順) は
[service-link-registration.json](service-link-registration.json) に集約し、形は
`tests/service-link-registration.test.ts` で検査する。鍵の登録・組の許可・権限付与・フラグ有効化は
実配備作業で、コードだけでは完了しない。

| 相手 | 受け口 | 残り |
|---|---|---|
| Excubitor | main 実装済み (`spec/interface/service-execute.md`・`service-link.md`) | Cernere 登録 (`service:control` 等) と配備・実接続確認 |
| Revisor | main 実装済み (`spec/interface/service-link.md`、status: implemented) | Cernere の組の許可と配備・実接続確認 |
| Memoria | main 実装済み (`spec/interface/service-link.md`)。`MEMORIA_SERVICE_LINK=1` と鍵・資格の設定が要る | Cernere 登録 (`diary:*`、`note:write`、`article:write`) と配備・実接続確認 |
| Actio | main 未実装。Actio PR #217〜#221 のスタックが未マージ | スタックのマージ・配備の後に Cernere 登録 (`actio-team:read`、`actio-task:read/write`)。済むまで `CONCORDIA_SERVICE_LINK_ACTIO` を点けない |
| Cernere | 登録の口は main 実装済み (`cernere-admin register-service-key` / `allow-service-link` / `list-service-links`、`spec/interface/service-link.md`) | 実鍵での登録実行 (運用作業) |

## まだしていないこと

- 別の PC のサービスからは受けない。
- 今の HTTP の口は、消さずに並べて残す。
