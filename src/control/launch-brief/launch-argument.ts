/**
 * Lictor へ「最初の依頼文は起動引数で渡す」と伝える env の組み立て (純関数)。
 *
 * Lictor が引数で渡せる provider は claude だけ。 他の provider には付けず、
 * `lictor.initial_prompt.fallback` を毎回出させない。
 *
 * @implements spec/feature/launch-brief-delivery.md §1
 */

export const LICTOR_INITIAL_PROMPT_FILE_ENV = "LICTOR_INITIAL_PROMPT_FILE";

export function launchArgumentEnv(provider: string, promptFilePath: string | null): Record<string, string> {
  if (provider !== "claude" || !promptFilePath) return {};
  return { [LICTOR_INITIAL_PROMPT_FILE_ENV]: promptFilePath };
}
