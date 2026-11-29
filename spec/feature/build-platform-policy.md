---
id: SPEC-CC-BUILD-PLATFORM
type: feature
title: OS 別ビルドの対象と配送
service: concordia
domain: revisor-local-pr
status: draft
actio: actio:0e51882c-9585-47ea-b81f-c8f3471df7fd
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

## Local PR 提出から配送まで

**CC-BUILD-PLATFORM-03**（UX-CC-S4、CC-INV-03/04/05）。Cc は新規提出、提出応答喪失後の PR 照合成功、審査再提出で Revisor が返した `repository`・`baseSha`・`headSha` を使う。登録テストには OS・ツールチェーン属性がないため、運用者が承認した変更範囲と OS 別テストを次の設定で突き合わせる。変更パスは Revisor の審査範囲と同じく、両 SHA の merge-base から head までの Git 差分から読む。ファイルの移動は削除と追加の両側で判定する。完全一致またはディレクトリ境界で一致する場合に対象とする。

- `CONCORDIA_REVIEW_BUILD_PROFILES` は運用者が管理する JSON 配列。1 リポジトリ・OS につき 1 要素とし、`repository`、`os` (macos または linux)、`changePrefixes`、`tests`、`inputs`、`arch`、`toolchain` (名前@版) を指定する。テスト名は実行先に登録した名前、入力は外部配送を承認したリポジトリ相対のファイル名とする。未設定、対象リポジトリ外、または差分の一致なしでは依頼を作らない。
- `CONCORDIA_REVIEW_BUILD_EXCHANGE` は `EXCUBITOR_REVISOR_BUILD_EXCHANGE` と同じ本社の絶対パスを指定する。profile の有効化には Revisor 本体の checkout が Cc の workspace root 配下に必要。運用者による設定が配送の有効化となる。
- Cc は PR ID・head・OS ごとに永続的に払い出しを確保する。Revisor の cloud-build request に、head の通常ファイルの Git blob だけから作った入力明細を渡す。Revisor の入力制限を適用し、入力の合計は 64 MiB までとする。Excubitor の検証済み loopback 管理口には保存済み依頼 ID のみを渡し、PR 本文や資格情報は送らない。
- 保存済み依頼 ID を記録してから 1 回だけ dispatch する。受付後・通信結果不明・Cc 再起動後は `reconcile` のみを使い、依頼期限まで結果を照合する。未確定のまま期限に達したことも通知する。Codex Cloud の配送が利用不可の場合は Excubitor の理由を表示する。
- Revisor が依頼と executor-reported 結果を所有し、Excubitor が配送記録と回収を所有する（Actio `actio:aff8e41f-8eef-481a-bef3-01059dbe8479`）。Cc は提出元セッションへ同じ PR・head・OS を添えて通知する。紐づくセッションがなければ Cc のログに記録する。結果は提出の戻り値、審査状態、マージ判断や auto-merge から独立している。

新規配送を止める場合は profile を無効化し、既存依頼の照合に交換パスを残す。払い出しの確保後、依頼 ID を保存する前に処理が中断した場合は、運用者が交換ディレクトリの依頼記録を確認して復旧する。同じ head の払い出しは自動で繰り返さない。実装を revert した場合も、既に払い出した依頼は保存済み ID で Excubitor に照合できる。

関連する先行タスクは `actio:3df3bdc9-3580-4baf-9f34-d09b09509829`。
