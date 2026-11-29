---
id: SPEC-CC-BUILD-PLATFORM
type: feature
title: OS 別ビルドの対象と配送
service: concordia
domain: revisor-local-pr
status: draft
actio: actio:3df3bdc9-3580-4baf-9f34-d09b09509829
---

# OS 別ビルドの対象と配送

UX-CC-W1/W3、UX-CC-S4。PR の検証を計画するときは、変更に必要な環境だけを選び、配送受付と審査結果を区別する。

| OS | ビルドプラットフォーム |
|---|---|
| Windows | 本社 |
| macOS | GROMAC 拠点 |
| Linux | Codex Cloud |

- **CC-BUILD-PLATFORM-01**。Windows はすべての変更で検証対象。正規のリポジトリ識別子が `LUDIARS/Revisor`、`LUDIARS/Excubitor`、`LUDIARS/Concordia` のいずれかで、呼び出し元が変更に必要な OS を指定した場合だけ、その OS を追加する。空の指定は Windows のみ。追加 OS ごとに依頼先は一意。
- **CC-BUILD-PLATFORM-02**（CC-INV-03/04/05）。Cc が対象 OS を決め、Revisor が PR・head・shard に紐づく依頼を交換ディレクトリに保存する。Cc の配送手順は、対象 OS とリポジトリが計画に一致する保存済みの依頼 ID だけを Excubitor の `POST /api/v1/revisor-builds/<requestId>/dispatch` へ渡す。Windows は既存の Revisor 検証で扱う。

OS 別ビルド要否は検証の呼び出し元から明示して渡す。既存の PR 提出経路で差分から推測して自動発行することはこの段階の範囲外。Revisor がビルド結果と審査状態を所有し、Excubitor が配送記録と結果回収を所有する（Actio `actio:aff8e41f-8eef-481a-bef3-01059dbe8479`）。受付後や通信結果が不明な場合は、同じ依頼 ID を使い Excubitor の `reconcile` で照合する。Codex Cloud への配送が利用不可の場合は Excubitor の理由を返す。

復旧時は、この変更を revert して Windows の既存経路を利用する。既に払い出した依頼は、保存済みの ID で Excubitor に照合する。
