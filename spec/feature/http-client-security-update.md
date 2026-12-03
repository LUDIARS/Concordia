---
title: axios と follow-redirects の依存更新
status: draft
task: actio:31919482-6c79-4669-a84b-229e8145811e
domain: tooling
---

UX-CC-W5 と UX-CC-S6 のサービス継続を支える依存保守。npm が管理する lockfile を更新する。
審査と成果の照合には CC-INV-04 と CC-INV-05 を適用する。

C-1 verifyHttpClientLockUpdate(before, after, releases): 対象の二つの lock 項目にだけ公開配布情報を反映し、親の要求レンジと他の項目を維持する

- `@slack/web-api` が要求する `axios@^1.16.0` を `1.21.0` に解決する。
- `axios` が要求する `follow-redirects@^1.16.0` を `1.16.2` に解決する。CVE-2026-111755、CVE-2026-111756、CVE-2026-116689 の修正を含む。
- 公開 npm registry の版別メタデータから version、tarball、integrity を取得する。親が修正版を許容しない場合や公開情報が確認できない場合は更新を留保する。
- Augur の計画に従い、基点からの限定差分を固定する。片方だけの更新、親レンジ、別依存、integrity の変更を回帰テストで扱う。
- 審査で影響を受けた既存の qs 回帰テストは、qs 更新時の前後のロックファイルを使う。将来の別依存更新を qs の更新内容に含めず、既存の差分検証を維持する。
- 復旧は修正コミットの revert と既存の依存復元手順に従う。
