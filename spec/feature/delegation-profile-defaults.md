---
type: feature
id: CC-DELEGATION-PROFILE-DEFAULTS
title: Delegation model versions and adjustable effort
domain: agent-delegation
status: draft
---

# Delegation model versions and adjustable effort

> 所属ドメイン: [`agent-delegation`](../domains/agent-delegation.domain.json)

neco の2026-10-04開始指示が実装範囲の根拠。UX-CC-AD-W1 に対応する。
Sol は sol (旧 sol-6-1) / 役割 sol、初期 medium。sol-xhigh の別テンプレートは削除する。
Sonnet は sonnet (旧 sonnet-5-5)。Opus/Fable は名前の movable を外し、2026-11-20 から版も外す (opus / fable、spec/feature/model-role-map.md §委託テンプレートの名前)。
effort は基本可変であり、起動時値を永久固定値として扱わない。

DP-01: 名前を更新しても既存 ID、編集済み prompt、モデル pin を保持する。
DP-02: 旧呼び出し名は標準名へ解決し、sol-xhigh を互換名として復活させない。
DP-03: 再seedは冪等。名前が衝突したときは既存行を上書きせず、改名しない (旧名の行を残す)。
DP-04: Sidecar は旧 sol-mid の依頼も新標準へ解決し、起動時 medium と既存所有権境界を維持する。
DP-05: Codex 実装委託の既定文は、変更したファイルと直接影響する範囲のローカルテストを提出前に実行するよう案内する。全件テスト、サービスの起動・再起動、稼働設定の変更には個別の明示依頼が必要。

DP-05 は UX-CC-AD-W1 / AD-S1 と CC-INV-02 に対応する。対象は `codexTemplate` が生成する Sol、Luna、Luna / xhigh。保存済み本文は起動時の既知テンプレート移行で、旧定型と全文が一致する場合に更新する。運用者が編集済みの本文は保持する。2026-11-13〜11-26 に、従来の案内を根拠に委託先がテスト実行を見送った事例が 5 件報告された。作業参照は `actio:657e4ee2-35ac-471d-8295-69662593a33e`。

C-634 plannedSeedTemplates(identifiers): Codex 実装委託の既定文に変更範囲のローカルテストと実行範囲の制約を明記する

C-635 upgradeCodexImplementationPrompt(callName, currentPrompt, plannedPrompt): Codex 実装委託の既知の旧定型本文に限り新しいテスト方針へ置き換える

状態所有者は DelegationRepo。呼び出し名ポリシーは純関数、seed は更新ユースケース。
モデルカタログは既存 owner の seed 経路で Sonnet5.5 を追加する。
復旧はIDを照合して名前を戻す。実行履歴や編集済み本文を再作成しない。
ローカル実テスト・起動・再起動未実施。Pf specs は403で仕様版未取得。
この文書は draft であり、実機評価済みやプロダクト承認済みとは扱わない。
