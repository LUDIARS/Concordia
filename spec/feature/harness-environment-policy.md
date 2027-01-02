---
id: CC-HARNESS-ENVIRONMENT-POLICY
domain: harness-reliability
status: draft
---
# 環境ごとの実行時判定

UX-CC-W1 / W2 / W5、CC-INV-01〜04・07。2026-12-30 12:19 JST の本人決定 2026-12-30-v1。決定内容は確定。製品の承認と配布は別工程。
利用者が複数 checkout で認可済み作業を続け、親管制で警告と安全拒否を別々に確認できること。

親 Cc が配布版と割当の正本を持つ。子は認証済み割当の環境・版、主体・組織・実対象 repo / branch・試行・期限・失効を検証し、登録された判定器が全内部結果を確定した後だけこの表を使う。自己申告、cwd、環境変数、過去の認証だけでは環境や実行可否を決めない。Cc #32 の親子契約案に従い、実行の再発行権・承認権を子に与えない。

- remove は運用上の述語と学習済みの同じ判定を退役する。過去の監査を保持。新しい警告、停止、引継ぎの契機にしない。task-branch の登録 checkout / branch 一致は不要。引数の形式や作業場所によらず本来の対象認可は必要。フローの実分離、利用者の承認、ファイル権限は別に検査。
- warn は該当を記録し、運用上の停止だけを警告にする。ライブ照会失敗、Git タイムアウト、detached で対象や未提出を証明できないときは独立の拒否。サービス操作、必要な検証、コード提出の承認も独立。keep は現在の判定と副作用を保持する。どの区分も未検出の操作に新しい警告を作らない。
- Claude と Git のフックは実行・通知・後処理を維持。内側の main / 誤送信 / 秘密 / 不可逆操作 / 審査 / 提出済み境界の拒否を外側の警告に置換しない。集約終了コードだけで中身が不明なら停止。フックの名前や通信障害を認可根拠にしない。既存の workspace 緩和や学習判定による再降格は禁止。
- C++ の入力は子の信頼境界内限定。環境と認可の証拠、独立保護、内部検査完了を判定器が供給する。未確認、未対応版、未知 ID・列挙値は収集不明として停止。安全拒否も個別の観測を保持。これは内部の最終判定用部品であり、認証 API ではない。

## 判定表

HQ は remove 9 / warn 15 / keep 40、Cloud は 9 / 17 / 38。順序は識別子ではない。

|ruleId|HQ|Cloud|
|---|---|---|
|`outside-scope`|remove|remove|
|`max-repos`|remove|remove|
|`task-branch`|remove|remove|
|`branch-before-edit`|warn|warn|
|`code-acceptance-requirements`|warn|warn|
|`task-branch-live-required`|warn|warn|
|`submitted-task-boundary`|keep|keep|
|`task-main-origin`|warn|warn|
|`no-main-push`|keep|keep|
|`contract-incomplete`|keep|keep|
|`ddd-evidence`|warn|warn|
|`no-service-start-in-session`|keep|warn|
|`code-acceptance`|keep|keep|
|`no-op-test-in-worktree`|keep|warn|
|`task-branch-restored`|warn|warn|
|`strong-model-impl`|warn|warn|
|`gate-repository-unnamed_branch`|warn|warn|
|`conflux-flow-isolation`|remove|remove|
|`bash-reset-hard`|keep|keep|
|`vibes-file-limit`|remove|remove|
|`plan-unapproved`|remove|remove|
|`vibes-scope`|remove|remove|
|`gate-repository-git_timeout`|remove|remove|
|`main-push-allowlisted`|keep|keep|
|`bash-sqlite-copy`|keep|keep|
|`team-worktree-restriction`|remove|remove|
|`bash-backup-removal`|keep|keep|
|`bash-worktree-merge`|keep|keep|
|`inquiry-read-only`|keep|keep|
|`private-team-publication`|keep|keep|
|`use-case-read-only`|keep|keep|
|`custos-unity-required`|keep|warn|
|`Claude:no-cd-guard`|keep|warn|
|`Claude:harness-guard`|keep|warn|
|`Claude:github-pr-guard`|keep|warn|
|`Claude:harness-gate`|keep|warn|
|`Claude:concordia-hook`|keep|keep|
|`Claude:claude-code-prompt.mjs`|keep|warn|
|`Claude:anatomia-supply`|keep|keep|
|`Claude:harness-supply`|keep|keep|
|`Claude:harness-intent`|keep|keep|
|`Claude:discord-image-reminder`|warn|warn|
|`Claude:code-convention-check`|keep|keep|
|`Claude:cpp-convention-check`|keep|keep|
|`Claude:anatomia-verify`|keep|keep|
|`Claude:track-active-repo`|keep|keep|
|`Claude:window-title`|keep|keep|
|`Claude:reply-language-stop`|keep|keep|
|`Claude:reply-timezone-stop`|keep|keep|
|`Claude:cleanup-active-repo.sh`|keep|keep|
|`Claude:stop-concordia-agent.sh`|keep|keep|
|`Claude:Lictor.exe（ユーザー設定）`|keep|keep|
|`Codex:MCP Hook`|keep|keep|
|`Codex:codex-prompt.mjs`|keep|keep|
|`Codex:discord-image-reminder`|keep|keep|
|`Codex:PostToolUse event`|keep|keep|
|`Codex:codex-security-hook`|keep|keep|
|`Codex:concordia-hook`|keep|keep|
|`Git:pre-push`|warn|keep|
|`Git:post-checkout`|warn|keep|
|`Git:post-commit`|warn|keep|
|`Git:post-merge`|warn|keep|
|`Git:post-push`|warn|keep|
|`Git:check.sh`|warn|keep|

## 収集と配布の受入条件

Cc #32 82e4c3db8ba6c633eceff5cb1dce704d5ec206af の spec/architecture/parent-worker-authority.md「実行時ハーネスの統合ログ」を別途適用する。判定器は各検出の重要度と全体の最終結果を分け、早期拒否も含めて内部 SFPC v4 harness.event schemaVersion 1 へ渡す。規則ごとに一意の eventId と同一判定に共通の evaluationId、正規の割当・試行、永続連番、観測時刻、定型要約、認可証跡参照のみ。該当なしの allow に限り ruleId は null 可。秘密、生入力、経路、例外は渡さない。独立拒否の登録規則 ID が無い場合は捏造しない。監査の欠落を記録する。

拠点で SFPC を終端し親へは認証済み管制 WSS のみ。永続キュー、同一 ID の再送、親の追記・重複排除後の連続 ACK、閲覧再認可を要する。未配達・欠番・競合・未照合は収集不明。配送で作業結果を変更せず実行もしない。

各環境で実際の配布物の版、適用されたフック、内側の判定分離、実認可、ログ表示と再送を確認してから有効化する。欠測は未確認。承認済み旧版と監査を保持し、不一致時は当該版の新規割当を止め、正規の配布経路で復旧する。
