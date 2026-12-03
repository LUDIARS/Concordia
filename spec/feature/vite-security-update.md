---
title: Web 開発サーバーの Vite 依存更新
status: draft
task: actio:d56f48cb-925c-4e33-afe6-aac665c6cff4
domain: tooling
---

Web の開発・検証環境を維持する依存保守（UX-CC-W5、UX-CC-S6）。
npm の Web 用ロックファイルが解決済みの版を保持し、審査と成果の照合には CC-INV-04 と CC-INV-05 を適用する。

C-1 applyViteLockPatch(before, release): Vite の版・配布 URL・integrity だけを公式配布情報に更新する

- 既存の Vite 6.4.3 を npm 公式配布の 6.4.6 に更新する。直接依存と各ピア依存の要求レンジを維持する。
- 6.4.6 の依存条件を既存の解決済み依存で満たすため、推移依存の更新は不要。
- 回帰テストでは変更箇所を Vite の三つのフィールドに限定し、異なる版の配布情報や対象外の基点からの更新を拒否する。
- 復旧する場合は修正コミットを revert し、既存手順で Web 依存を復元する。
