# PR #4429 の HTTP 審査で WebSocket テストがタイムアウト

- 発生日時 2026-12-01 15:02 JST
- 対象 Revisor local PR #4429、Actio `actio:352ac91a-3519-4571-a3d3-8cbe1b186134`
- 審査対象 `f100acd24`、基準版 `557728dec`

## 証拠と原因

Augur の実行 `r-20261201060207384-1ef55c6c` では、`http-interface` の 113 件が同一の Vitest プロセスで実行された。`src/api/ws-claim-rejection.test.ts:50` の存在しないセッション ID を拒否するテストが約 5,075 ms で失敗した。記録された `STACK_TRACE_ERROR` は Vitest のタイムアウト処理がテスト登録時のスタックを付けるために使う。残り 112 件はアサーション成功後にプロセスの終了コード 1 が波及した。`startup-policy-check.test.ts` と `ReactionSkillWorkflows.test.tsx` もその 112 件に含まれる。

3 ファイルの単独実行は両版で終了コード 0。Web ディレクトリからの単独実行には `NODE_ENV=test` を明示した。ホストの `NODE_ENV=production` を継承すると両版とも `React.act is not a function` で終了コード 1 になった。審査が使うルート設定はテスト環境を指定しており、Web のアサーションは審査でも成功している。審査時にループバック接続が遅れた箇所は保存された出力から特定できなかった。

## 対応と確認範囲

WebSocket テストでループバックの接続・切断を待つ上限を 20 秒にし、接続時のエラーをテストへ返す。各テストの後にクライアント切断と HTTP サーバー終了を待機する。接続には既存の `ws` と `attachWsServer` を、確認には既存の拒否理由と正常接続のアサーションを再利用した。セッション認証の境界は CC-INV-02、オートループ Web UI の境界は UX-CC-AL-01 と CC-AL-INV-08〜10。復旧は今回のテスト修正のコミットを取り消す。データ移行は不要。

単独実行は以下の 10 ファイルすべてが終了コード 0。バックエンドの `npm run typecheck` と Web の `tsc --noEmit -p tsconfig.json` も終了コード 0。

- `src/api/ws-claim-rejection.test.ts`
- `src/api/sessions/startup-policy-check.test.ts`
- `src/api/auto-loop.test.ts`
- `src/auto-loop/status-policy.test.ts`
- `src/auto-loop/tick.test.ts`
- `src/discord/auto-loop.test.ts`
- `src/taskflow/actio-categories.test.ts`
- `src/taskflow/actio-store.test.ts`
- `web/src/pages/settings/sections/ReactionSkillWorkflows.test.tsx`
- `web/src/pages/settings/sections/AutoLoopSection.test.tsx`

審査で終了コード 1 に関連した 3 ファイルをルート設定と JSON reporter で一括実行し、23 件通過、終了コード 0。審査の 113 件一括実行とサービス起動は未実施。
