---
task: stall-memory-gc-record
project: Concordia
kind: 実装
created: 2026-12-01T00:00:00.000Z
memory_links: []
---

# 停止の記録にメモリ使用量と GC の時間を足す

## 目的

neco 指示 (2026-11-30)「Cc または Lictor が途中で止まって無反応になる。原因調査」→ (2026-12-01)
「メモリの記録を足す」。停止中のスタック採取で得た 3 件はいずれも 10 秒周期の timer の入口で、
停止が解けた後に最初に走った JS を指すだけだった。GC か PC のメモリ不足かを記録から見分ける。
Actio: `actio:7093c010-f951-41ef-87fc-609f93cfe0d9`。

spec: `spec/feature/runtime-function-metrics.md`「停止記録のメモリと GC」。

## 受入条件

1. `stall-stacks.jsonl` の `pending` / `captured` と `event loop stalled` ログに、process のメモリ、
   V8 の heap 上限、直近の GC、OS の空き・全体メモリが載る。
2. 停止区間に重なる GC の合計時間と最長が記録に残る。
3. main の直前サンプルで代用した値は、代用であることと古さが記録から分かる。
4. 常時の負荷が小さく、GC の履歴に件数の上限がある。
5. 単体テストが通り、spec を更新し、`cc.acceptance.json` の末尾に追記する。
6. PR に価値・不変条件・対象境界 (observability)・復旧方法・実施と未実施の検証を書く。
