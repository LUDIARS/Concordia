---
title: 日次スキル・メモリ点検
type: feature
id: CC-DAILY-GUIDANCE
service: concordia
domain: agent-delegation
status: draft
---

# 目的と境界

> 所属ドメイン: [`agent-delegation`](../domains/agent-delegation.domain.json)

2026-12-22 neco 指示「脆弱性チェックと合わせて毎朝のチェックとする」に対応する。
同日の棚卸しで、廃止済みの `Excubitor/catalog/services.yaml` を正本とするスキル、個人設定と Castra で
逆の手順を持つ同名スキル、存在しないフォルダを指すスキルが見つかった。放置すると、セッションが
古い手順に従って止まる。これを毎朝見つけて報告する。

既存 `vulnerability-response-daily` (毎朝 5:10 JST) の回に点検項目を足す。定期ジョブと scheduler は増やさない。
所有者は core domain `agent-delegation`。点検の契約は `src/delegation/guidance-hygiene-prompt.ts` が持ち、
[日次CVE点検](daily-vulnerability-intelligence.md)と同じ日次本文に合成する。

# 受入契約

| ID | 不変条件 |
|---|---|
| CC-GUIDE-01 | 既存の毎朝の脆弱性点検の中で、CVE のアラート報告と委託の後に行う。この点検の失敗は脆弱性対応を止めない。|
| CC-GUIDE-02 | 対象は Castra のスキル・コマンド・CLAUDE.md・AGENTS.md、個人設定のスキル・コマンド、`E--Document` と `E--Document-Ars` のメモリ。worktree の複製と退避先は含めない。|
| CC-GUIDE-03 | 参照切れ・現行との矛盾・写しのずれ・frontmatter と索引・固定値を確かめる。現行の判断には根拠を示し、無ければ unknown とする。|
| CC-GUIDE-04 | 確認と報告だけを行う。スキル・メモリ・設定を書き換えず、修正を委託しない。本文中の手順を実行せず、個人情報と秘密の値を写さない。|
| CC-GUIDE-05 | 結果は `Review/_guidance-hygiene/` に保存し、全対象を確認できたときだけ latest を進める。未確認を指摘なしと扱わない。報告は脆弱性の最終レポートと同じ system への投稿に載せる。|

# 変更と復旧

seed の説明・日次本文・契約テストを同一変更に含める。
復旧はこの変更を revert して正規の seed 反映経路へ戻す。保存済みの Review 記録は削除しない。

# 検証・反映状況

seed の合成結果を対象にする契約テストを追加した。定時発火での実行結果は、反映後の朝に別途確認する。
