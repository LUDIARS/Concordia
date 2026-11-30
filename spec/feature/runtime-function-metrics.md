---
type: feature
title: "Runtime function metrics"
description: "HTTP と主要 Discord callback の call count・成功/失敗・duration を in-memory 集計し、Vestigium event と snapshot API に公開する AOP instrumentation。"
service: concordia
domain: observability
tags:
  - instrumentation
  - metrics
  - aop
  - discord
  - http
  - vestigium
status: implemented
updated: 2026-08-03
---

# Runtime function metrics

> 所属ドメイン: [`observability`](../domains/observability.domain.json)

## 目的

Concordia の HTTP request と主要 Discord callback の呼び出し回数、成功/失敗、duration を
process 内で集計し、遅い・頻発する・失敗する実行点を function 単位で観測できるようにする。
instrumentation の reporter failure が application 本体の戻り値や例外を変えないことを不変条件と
する。

Concordia 配線は [`src/instrumentation.ts`](../../src/instrumentation.ts)、汎用 runtime / aggregator
は [`lib/aop-metrics/src/index.ts`](../../lib/aop-metrics/src/index.ts)、HTTP install は
[`src/app.ts`](../../src/app.ts)、Discord 配線は [`src/discord/bot.ts`](../../src/discord/bot.ts)。

## 有効化

`CONCORDIA_AOP_METRICS=0` のときだけ無効。それ以外は既定で有効。無効時は middleware / snapshot
route を追加せず、function wrapper は元 function をそのまま返し、method wrapper は no-op restore
handle を返し、集約サマリ timer も張らない。

`CONCORDIA_AOP_METRICS_STREAM=1` のとき、全 record を per-record で Vestigium へ流す旧挙動に戻し、
集約サマリ timer は張らない。短期デバッグ用の opt-in。

## metric record

各記録は `service`、`domain`、`kind`、`target`、安定 tags、`status`、`duration_ms`、
`error_name`、timestamp を持つ。Concordia は service/domain を `concordia` とし、error message
本文は記録しない。

集計 key は service / domain / kind / target / sort 済み tags。aggregate row は calls、ok、errors、
total/avg/min/max/last duration、last status/time、error name 別件数を持つ。同期関数と Promise-like
関数の両方で成功・失敗を記録し、元の返り値または例外を保持する。

reporter の例外は instrumentation 内で握り、処理本体へ伝播させない。

## Vestigium 出力

Vestigium への書き出しは per-record ストリームと集約サマリの 2 系統。

| 系統 | message | level | 条件 |
|---|---|---|---|
| per-record | `lapilli.function_metric` | `warn` | status `error` の record。既定で `error` のみ |
| per-record | `lapilli.function_metric` | `info` | status `ok` の record。`CONCORDIA_AOP_METRICS_STREAM=1` のときだけ |
| 集約サマリ | `lapilli.function_metric.summary` | `info` | 60 秒間隔。既定 (stream 無効時) のみ |

成功 record を per-record で流すと秒 10 行を超え、log 集積と scan 圧が膨らむため、既定では
in-memory 集計と 60 秒サマリ 1 行に畳む。成功 record を落としても aggregate と snapshot API の
値は変わらない（reporter と aggregator は独立）。

集約サマリの ctx は `interval_ms`、前回サマリからの新規 call 数 `since_last_calls`、process 起動
からの累計 `totals`、call 数上位 20 target の aggregate row `top`。totals は limit 適用前の全 row
から取るため process 全体の値。**前回サマリから新規 call が無い interval では何も出さない**
（aggregate は累計なので、無風区間で同一内容が積もるのを防ぐ）。summary timer は `unref` 済で
process 終了を妨げず、内部の例外は握り潰して host へ伝播させない。

## HTTP instrumentation

全 path の middleware が request duration を測る。HTTP status 500 以上を error とし、throw された
例外も error name を記録して再 throw する。target は `api.<METHOD> <normalized-path>`。

path segment は decimal ID、UUID、24 文字以上の hex をそれぞれ `:id` / `:id` / `:hex` に正規化し、
個別 ID ごとの metric cardinality 増大を防ぐ。

## Discord instrumentation

instrument 対象は client ready、event bus route、message create/ingress、reaction add/remove、
interaction create/dispatch、monitor refresh、PR queue refresh、status reconcile、stale channel sweep。
target は `discord.*` の固定名、kind は `discord`。

## snapshot API

有効時に `GET /v1/instrumentation/functions` を追加する。

| query | 意味 |
|---|---|
| `service` / `kind` / `domain` | aggregate row の完全一致 filter |
| `limit` | 正の整数だけを採用 |
| `sort` | `calls` / `totalMs` / `avgMs` / `maxMs` / `lastAt`。既定 `totalMs` |

response は `generatedAt`、filter 後 row から再集計した totals、sort 済み rows。in-memory state は
process restart で失われる。内部 API `resetFunctionMetrics()` は全 aggregate と集約サマリの基準値を
消すが、HTTP reset endpoint は提供しない。

## 制約

- metric aggregation は永続 database ではなく process memory。長期履歴は Vestigium event 側で扱う。
- snapshot の totals は filter と limit 適用後の rows の合計であり、必ずしも process 全体ではない。
- HTTP metric endpoint は `/v1/admin/*` ではないため、app の admin auth middleware 対象外。

## 契約テストの境界

Vestigium 出力契約を検証するテストは、親プロセスの `CONCORDIA_AOP_METRICS` と
`CONCORDIA_AOP_METRICS_STREAM` のどちらにも依存させない。テスト内で前者を `1`（有効）、後者を
`0`（既定の error のみ per-record）に固定してから instrumentation module を fresh import し、
終了時に元の環境値と module cache を復元する。これは `observability` ドメインの出力契約だけを
検証するための隔離であり、本番で `CONCORDIA_AOP_METRICS=0` を指定したときの無効化契約や業務
ロジックを変更しない。

## イベントループ停止時の被疑者記録

イベントループが止まっている間はログを書けないため、停止の記録は明けた直後の
`event loop stalled` 1 行だけになる。lag と handle 数では **誰が止めたか** が残らず、
事後にはログの空白から推測するしかない。

HTTP middleware は処理中のリクエストを台帳に載せ、停止監視は復帰後の検知時点に未完了な
リクエストのスナップショットを `event loop stalled` に添える。経過時間の長い順に上限件数だけ
出し、全体数は別に添える
(ログ 1 行の肥大を避けつつ、絞られたことを読み手に伝える)。path は資格情報を redact し、
異常に長い request target は上限長で切ってから台帳へ保持する。

これは因果の証明ではなく相関材料である。timer / 定期ジョブによる停止中にも HTTP リクエストは
未完了になり得る一方、同期 HTTP handler は監視 timer の発火前に完了して台帳から消え得る。
台帳が空だったことも切り分け材料にはするが、それだけで原因を断定しない。

## イベントループ停止中のスタック採取

停止明けの記録では、timer や定期ジョブのように HTTP 台帳に載らない処理を特定できない。
backend は別 thread の見張りを常駐させ、停止している最中の main thread の実行スタックを残す。

価値: 次に Cc が無反応になったとき、塞いでいた関数を記録から指せる。

### 不変条件

- 平常時は Debugger を有効にしない。有効にするのは停止を検知してから採取が終わるまで。
- 採取で main を止めたら、記録より先に再開する。
- 1 回の停止 (進まなくなった heartbeat の値 1 つ) につき採取は 1 回。
- 残すのは関数名・script の URL・行・列だけで、scope や変数の値は残さない。内側から最大 40 frame。
- 見張りの起動・書込・通知の失敗は backend を止めない。見張りは process の終了を妨げない。

### 動き

main thread は 100ms ごとに現在時刻を共有メモリへ書く。worker は 250ms ごとに読み、閾値
(既定 5000ms) 以上進んでいなければ inspector で main を一時停止して call frame を得る。
記録は worker が JSONL (既定はサービスログと同じディレクトリの `stall-stacks.jsonl`) へ直接追記し、
main が動けるようになった時点で `event loop stall stack captured` をログへ出す。ログの frame は
内側から 20 件まで。JSONL は起動時にサービスログと同じ保持ポリシーで世代交代する。

| `outcome` | 意味 |
|---|---|
| `captured` | 停止中の (または直後の) スタックを採れた |
| `pending` | 3 秒待っても一時停止できない。main がネイティブ処理や同期 I/O から JS へ戻っていない。戻れば `captured` が続く |
| `error` | inspector の操作に失敗した |
| `recovered` | 停止明けに足すメモリと GC の記録 (下記「停止記録のメモリと GC」) |

どの記録も `stalledSinceAt` (進まなくなった heartbeat の時刻) を持ち、同じ停止の記録を束ねられる。

### 読み方の限界

- 一時停止は JS を実行する箇所でしか効かない。ネイティブ処理中の停止は、JS へ戻った最初の位置が
  採れる。
- `stallEnded: true` は、止まった時点で heartbeat が進んでいたことを表す。停止明けの別の処理を
  止めた可能性があり、frame を原因の証拠にしない。
- URL・行・列は実行されたコードの位置。`dist` 起動では出力された `.js`、`tsx` 起動では変換後の
  コードの位置になる。
- PC のサスペンドや時計の飛びでも heartbeat は古くなり、記録が 1 件出ることがある。
- 割り当てと組み込み関数だけを続ける JS のループでは、一時停止がループを抜けるまで効かず、
  抜けた後に最初に呼ばれた関数が採れることがある (Node 24 で確認)。`pauseDelayMs` が大きい
  記録の frame は、その位置だけで「JS の実行は塞いでいない」と判断しない。

### 無効化と復旧

`CONCORDIA_STALL_STACK=0` で起動すると見張りを作らない。閾値は `CONCORDIA_STALL_STACK_MS`、出力先は
`CONCORDIA_STALL_STACK_FILE`。永続状態を持たないので、取り消しは変更の revert で足りる。

### 構成

- 判定と整形 (純関数): [`src/metrics/stall-stack-policy.ts`](../../src/metrics/stall-stack-policy.ts)
- 起動と停止: [`src/metrics/stall-stack-watchdog.ts`](../../src/metrics/stall-stack-watchdog.ts)
- inspector と JSONL の adapter: [`src/metrics/stall-stack-worker.ts`](../../src/metrics/stall-stack-worker.ts)
- 子 process の検証用入口: [`src/metrics/stall-stack-watchdog.fixture.ts`](../../src/metrics/stall-stack-watchdog.fixture.ts)
- 配線: [`src/bootstrap/core.ts`](../../src/bootstrap/core.ts)

## 停止記録のメモリと GC

停止中のスタックだけでは、JS の実行ではない停止 (GC、PC のメモリ不足によるページング、process の
一時停止) を区別できない。停止の記録にメモリ使用量と GC の時間を添える。

価値: 次に停止が起きたとき、GC が時間を使ったのか、PC のメモリが足りなかったのかを記録から切り分けられる。

### 不変条件

- 常時の処理は、GC の通知を上限つきの履歴へ積むことと、main の値を 1 秒ごとに worker へ渡すことだけ。
- GC の履歴は直近 512 件と、100ms 以上の GC 64 件まで。
- main でしか読めない値を停止中の記録へ載せるときは、代用した値であることと、その古さを書く。
- 停止中の GC の時間が分からない記録に「0 件」を書かない。
- 観測の失敗は backend を止めず、停止の記録そのものも止めない。
- `stall-stacks.jsonl` へ追記するのは worker だけ。

### 記録する値

停止中の `pending` / `captured` / `error` は worker が書く。`resources` の内訳は次のとおり (容量は byte)。

| 項目 | 中身 |
|---|---|
| `rssBytes` / `osFreeBytes` / `osTotalBytes` | worker が記録の時点で読んだ process の常駐量と OS の空き・全体 |
| `main.source: "main-last-sample"` | heap の値は worker から読めないため、停止前に main が送った直近サンプルで代用している |
| `main.sampledAt` / `main.ageMs` | そのサンプルの時刻と古さ。停止の長さの分だけ古くなる |
| `main.memory` / `main.heapSizeLimit` | `process.memoryUsage()` と V8 の heap 上限 |
| `main.recentGc` | サンプルの時点で main が受け取り済みの直近 10 件の GC (`kind` / `at` / `durationMs`) |

GC の通知は main の event loop で届くので、停止中の記録に停止区間の GC の時間は載らない。
main が動けるようになると、通知が届くのを 1 巡待ってから `outcome: "recovered"` の行を追記する。
`main.source` は `main-after-recovery` (停止明けに読んだ値) になり、`gcOverlap` が付く。

| `gcOverlap` | 中身 |
|---|---|
| `count` / `totalMs` | 停止区間に重なった GC の件数と、区間内に収まる部分の合計 |
| `maxMs` / `maxKind` | 区間内に収まる部分が最も長い GC とその種類 |
| `truncated` | 区間内の GC が履歴の上限で失われた可能性がある。件数と合計は下限 |

`event loop stalled` ログにも停止明けの `resources` (`gcOverlap` を含む) を添える。区間は監視タイマーの
直前の発火から検知まで。GC を観測できない場合は `gcOverlap` を省き、値を読めない場合は
`resources: null` で記録する。

### 読み方

- `gcOverlap.totalMs` が停止時間の大部分なら、GC が時間を使っている。`heapUsed` が `heapSizeLimit` に
  近ければ heap の圧迫を疑う。
- GC の時間が長く `osFreeBytes` が小さければ、GC がページアウトされたメモリに触れて遅くなった可能性がある。
- GC の時間が短く `osFreeBytes` が小さければ、PC のメモリ不足による停止を疑う。
- どちらでもなければ、この値では原因を特定できない。同期 I/O や process の一時停止が残る。
- 空きメモリは停止中の 1 時点の値で、因果の証明にはならない。

### 構成

- 区間集計と整形 (純関数): [`src/metrics/stall-resource-policy.ts`](../../src/metrics/stall-resource-policy.ts)
- メモリと GC の読み口 (adapter): [`src/metrics/runtime-resource-probe.ts`](../../src/metrics/runtime-resource-probe.ts)
- 停止区間の起点: [`src/shared/event-loop-monitor.ts`](../../src/shared/event-loop-monitor.ts)
- 停止中の記録と追記: [`src/metrics/stall-stack-worker.ts`](../../src/metrics/stall-stack-worker.ts)
- ログ 1 行への写し: [`src/metrics/stall-stack-policy.ts`](../../src/metrics/stall-stack-policy.ts)

### 無効化と復旧

`stall-stacks.jsonl` 側は `CONCORDIA_STALL_STACK=0` で止まる。`event loop stalled` への添付には個別の
無効化は無い。永続状態を持たないので、取り消しは変更の revert で足りる。

## 関連

- [observability setup](../setup/observability.md)
- [error pipeline](./error-pipeline.md)
- [test design](../test/test-design.md)
