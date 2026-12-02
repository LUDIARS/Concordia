---
title: Genius model / effort review
status: implemented
domain: analysis-core
---

# Genius model / effort review

> 所属ドメイン: [`analysis-core`](../domains/analysis-core.domain.json)

## Scope

DiscordからのSession Spawnと、LictorがCcへ通知するtask変更を対象に、同じprovider内の
model / reasoning effortがタスクに適切かを再評価する。

## Flow (2026-08-14 契約吸収後)

model / effort 判定はセッション契約 (session-contract) の三段判定へ吸収された
(contract-absorb-model-review)。 単発の `mreview:` 確認ダイアログと spawn 前 /
task-change 後の独立経路は撤去済み。

1. `session.started` / `session.task_changed` で契約 lifecycle が走る。
2. seed tier: runtime が実際に報告した model / effort (`sessions.metadata`) があれば
   現在値として契約に載せ、 LLM tier の比較対象にする。 不明なら null (未決) のまま渡す。
3. LLM tier (`src/contract/model-review-adapter.ts`): human 決定で固定されていない model / effort を
   Genius へ問い合わせる。 miss (score閾値未満 / Genius不在) は未決に戻し、 judge へ
   フォールバックしない。 Genius hit 時だけ Cc の小型 judge が model catalog と provider 別
   effort 候補から一組を選び、 `decided_by: "llm"` として契約に記録される。
4. human tier: なお未決なら契約質問カード (1 枚) に束ねられ、 回答が
   `decided_by: "human"` で契約に載る。 human 決定は以後の再判定でも最優先で保持される
   (`preserveHumanDecisions` / `patchContractHuman`)。
5. 契約の model / effort 決定 (llm / human) が現 runtime と異なる場合、
   `src/contract/runtime-apply.ts` が Lictor `/v1/runtime/model-effort` へ反映する
   (旧 `applyRuntimeModelReview` 経路を契約側から呼ぶ)。

## Runtime switch boundary

- model / effort は英数字と `._:/-` だけからなる識別子に限定し、 改行・制御文字を含む
  human override を Lictor へ渡さない。
- Claude: Lictorが`/model <id>`、続いて`/effort <level>`を送る。
- Codex TUI: `/model`は選択UIであり、正確な非対話指定を保証できない。Lictorは409と
  再Spawn/手動選択案内を返し、catalog順を仮定したキー操作はしない。
- Codex App Server delegation: turnごとにmodel / effortを明示できるため、次turn設定として扱える。

## Source boundary

このキャッシュhit/miss制御に使うのはGeniusだけで、Anatomiaや一般HTTPキャッシュの結果は
model / effort切替条件に含めない。

## 高度推論モデルへの振り分け評価（2026-12-02、draft）

Actio `actio:238ab59d-305c-4071-bfc1-09c1b21af2cd`。対象価値は UX-CC-W1/W2、
UX-CC-AD-W1、シナリオは AD-S1。CC-INV-02/04 と CC-IAM-02/05 に従い、候補の提案と
起動許可、人間の確定判断、実際の起動結果をそれぞれ扱う。選定の根拠は選定側、
稼働中のモデル・推論強度はセッション契約、モデル候補と使用枠は既存のカタログと adapter が持つ。

### 既存成果と対象経路

Concordia の Actio 一覧、Revisor の PR 題名、追跡済みの仕様と Git 履歴から関連成果を探した。
同じ評価の完了 PR や精度集計、SS ドキュメント整備の元依頼と確定ラベルは確認できなかった。
以下を既存成果として参照し、評価のための Actio タスクを重ねて登録する必要はない。

| 経路 | 確認した既存成果と今回の扱い |
|---|---|
| フォーラムの候補推奨 | [`classifyForumTaskKind`](../../src/delegation/forum-model-suggest.ts) は題名と本文全体の部分一致を使い、設計・レビュー、雑用、実装の順で決める。該当語がなければ実装。実装は枠により Opus または Sol、設計は Fable または Opus、雑用は Sonnet または Terra を推奨する。人間がカードで選び直せる。内部 Agent 選定も同じロジックを使用するため、分類変更を検討する際は両方を評価する。 [フォーラム仕様](subsidiary-delegation.md)・[内部 Agent 仕様](internal-agent-model-policy.md) |
| Genius によるモデル再評価 | Git `de8ff6da5` 以降はセッション契約に統合済み。[`GeniusModelReviewService`](../../src/model-review/service.ts) は通常 0.6 以上のカードがあれば小型 judge に同じ provider の候補を渡す。カードを得られない場合や judge が失敗した場合は未決に戻り、人間決定は保持する。明示選択を優先するこの境界と、根拠カード ID の保存を再利用候補とする。 |
| Astra With Sidecar | Actio `actio:2261f19a-e365-4302-8e8f-065c01354f9e` と Revisor #2150。親が判断を保ち、範囲の確定した仕事を Sol に渡す基準は再利用できる。親子の起動判断をフォーラムの作業分類に転用すると目的がずれるため、判断資料として参照する。仕様上、分類器は未設定で、#3994 では新規委託の選択肢から非表示にした。 [Sidecar 仕様](astra-with-sidecar.md) |
| 明示テンプレートと推論強度 | `astra-mid` / `opus-mid` の名前だけから仕事の分類結果は分からない。テンプレート指定、使用枠に基づく同じ階層内の置換、既に選ばれたモデルの effort の決定は別の入力を持つ。これらを一括して分類精度の集計に入れない。 [モデル階層仕様](delegation-model-tiers.md)・[effort の分類](../../src/delegation/effort-policy.ts) |

### 作業の判定基準と現行ルールの照合

設計、原因や影響範囲を確定する調査、根拠を評価して内容を起こす執筆には Astra / Opus 級の高度推論を使う。
対象と期待結果が固まった実装は Sol 等、参照先が決まった軽調査や文章整理は Sonnet / Terra を候補とする。
判断と実装が同居する依頼は、必要な判断を確定してから実装を分けられるかを見る。
「SS ドキュメント整備」だけでは原典の照合や新規判断が必要か不明なので保留する。
下表は元依頼の代用として作った例文をソースの判定順に手で照合したもので、既存コードやモデルを実行した結果ではない。

| 例文 | 評価上の期待 | 現行ルールから読める分類 | 理由 |
|---|---|---|---|
| 認証境界と移行方針を設計する | 高度推論 | 設計・レビュー | 方針と設計の判断が要る |
| 配達停止の原因と影響範囲を調査する | 高度推論 | 設計・レビュー | 原因が未確定で、複数の根拠の照合が要る |
| SS ドキュメントを起草し、矛盾する資料を読み、根拠と採否を書く | 高度推論 | 雑用 | 「ドキュメント」で一致し、出典の評価と採否を拾えない |
| 承認済み仕様どおり API の入力検証を実装する | 実装 | 設計・レビュー | 「仕様」が「実装」より優先される |
| 決定済みの期待値で入力検証を実装する | 実装 | 実装 | 対象と期待結果が決まっている |
| 公開済み一覧から対応版番号を調査する | 軽作業 | 設計・レビュー | 「調査」が「一覧」より優先される |
| SS ドキュメントの既存見出しとリンクを整理する | 軽作業 | 雑用 | 指定された範囲の編集で済む |
| SS ドキュメント整備 | 保留 | 雑用 | 成果と必要な判断の範囲が不明でも分類が確定する |

3 分類に対応付けられる例は 7 件中 4 件が一致し、保留すべき 1 件にも現行ルールは分類を返す。
これは誤分類の仕組みを説明するための例で、運用上の精度や Astra / Opus-mid の起動割合の推定には使えない。

### Genius の確認と改善可否

`work` / `public` / `impl-design` で、成果物に必要な判断の深さを尋ねる照会を 1 種類行った。
CLI は応答に追加されたフィールドを拒否したため、同じ条件を公開カードの照会 API に渡して 3 件を読んだ。
`01KZ6C9PCV2XC6P8T9GD1J4KKV` は信頼境界・互換性・復旧を決める仕様化、
`01KXY6SM6WWSKPH8XBR48H0QMM` は読者ごとに情報を配分する文書設計、
`01KZ5KB4TCQ3T53AS5V9KB1ZNP` は分散した仕様の正本を定める判断を扱う。
いずれも文書形式だけで判断の深さを決められないことの根拠になる。類似度は約 0.598〜0.601 に集中し、
既定値 0.6 以上は 1 件だった。この照会は既存サービスが組み立てるクエリや judge の実行を含まない。
カードには三つの作業区分を直接判定した記録がないため、スコアから分類精度は求められない。
Genius 照会自体の既存調査は Actio `actio:70412c27-8bd2-4f84-aab5-0e2513a61ebe`（Revisor #4205）。

**改善候補は、成果物と残っている判断を先に分類し、曖昧な事例に限って Genius を判断材料にすること。**
明確な依頼には決定的な分類を使い、曖昧な場合は元の判断経路に保留として返す。
既存の Genius adapter・モデルカタログ・人間決定保持は再利用候補になる。
フォーラム推奨を既存セッション契約の judge に直結すると、使用枠・選択・起動の境界まで変わるため採らない。
カードの取得失敗・低い確度・紛らわしい前例に対しても推奨の確定、権限拡張、起動を行わない。

改善の採否は、許可後に匿名化した既存依頼を経路別に抽出し、高度推論・実装・軽作業・保留を人間が付けた固定事例で判定する。
同一事例に現行の語彙判定、成果物と判断の深さに基づくルール、曖昧時だけ Genius を参照する案を適用する。
混同行列と区分別の適合率・再現率、保留率、高度推論への過剰振り分けと見逃し、照会の追加時間を比較する。
SS は具体的な起草、決まった編集、範囲不明をそれぞれ含める。許可された場合に限り、既存の
[フォーラム分類テスト](../../src/delegation/forum-model-suggest.test.ts)、
[内部 Agent 選定テスト](../../src/delegation/internal-agent-policy.test.ts)、
[Genius 再評価テスト](../../src/model-review/service.test.ts) を使い、明示選択、根拠が得られない時、候補枠不足も回帰確認する。
`augur plan` の現行挙動を先に把握する計画に沿って、今回はソースと評価事例を照合した。
テスト実行、運用精度の計測、サービス操作、モデル選定ルールの変更は許可範囲に含まれないため未実施。
今回の評価記録の撤回は文書コミットの取り消しで行える。
