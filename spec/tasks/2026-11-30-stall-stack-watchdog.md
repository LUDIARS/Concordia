---
task: stall-stack-watchdog
project: Concordia
kind: 実装
created: 2026-11-30T00:00:00.000Z
memory_links: []
---

# 停止中の実行スタックを記録する見張り

## 目的

neco 指示 (2026-11-30)「Cc または Lictor が途中で止まって無反応になる時がある。原因調査」。
調査で Cc の event loop が丸ごと止まる事象 (16〜74 秒) を確認したが、既存の停止監視は停止明けの記録しか
残せず、塞いだ処理を特定できなかった。人間が選んだ方針は「停止中の実行スタックを記録する見張りを足す」。
Actio: `actio:99541912-c51d-4c57-9b4e-62b00c8bec06`。

spec: `spec/feature/runtime-function-metrics.md`「イベントループ停止中のスタック採取」。

## 受入条件

1. main が閾値以上同期ブロックしたとき、塞いでいる関数名を含むスタックが JSONL と Cc ログに残る。
2. 平常時は Debugger を有効にしない。
3. 新規テストが通る。
4. `cc.acceptance.json` に source と tests を対応付ける。
5. PR に価値と不変条件・対象境界 (observability)・復旧方法・実施と未実施の検証を書く。
