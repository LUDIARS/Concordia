/**
 * リアクションワークフローの headless 実行を止める runner (別アカウント方針)。
 *
 * headless 実行は他人の投稿を材料に agentic に動く。 Concordia 自身の推論は別アカウント (組織名義の API キー) で
 * `--bare` 起動に固定したが、 bare は hooks・CLAUDE.md を読まないので、 この経路の安全の前提 (hooks による制限・
 * Memoria 連携) が外れる。 「専用の設定フォルダ + API キー」方式へ移すまで、 起動せず理由を返す。
 * 個人ログインでの実行にも戻さない。
 *
 * runner の型は呼び出し側 (ReactionWorkflowRunner) の注入口に合わせ、 オプションは読まない。
 *
 * @implements spec/feature/separate-account-one-shot.md §6 (据え置き)
 */

export const REACTION_HEADLESS_SUSPENDED = "reaction_workflow_headless_suspended";

export const REACTION_HEADLESS_SUSPENDED_MESSAGE =
  `${REACTION_HEADLESS_SUSPENDED}: リアクションワークフローの headless 実行は、別アカウント (組織名義の API キー) の`
  + "専用設定フォルダ方式へ移すまで止めています。 個人のログインでは動かしません。";

export async function suspendedReactionHeadless(): Promise<{
  ok: false; stdout: string; stderr: string; exit_code: null; duration_ms: number;
}> {
  return { ok: false, stdout: "", stderr: REACTION_HEADLESS_SUSPENDED_MESSAGE, exit_code: null, duration_ms: 0 };
}
