/**
 * AI が返信していることの表示 (設計 第 4.4 章「AI が返信するときは、AI であることを表示する」)。
 *
 * セッションの発言を Discord の webhook・Slack の投稿として出すときの表示名に、 この印を前置する。
 * 人間の発言の転記 (相手のプラットフォームからのミラー) には付けない。
 *
 * @implements spec/feature/conversation-hold.md §AI の表示と告知
 */

export const AI_DISPLAY_TAG = "[AI]";

/** 表示名に AI の印を前置する。 すでに付いていれば付け直さない。 */
export function withAiDisplayTag(name: string): string {
  const trimmed = name.trim();
  return trimmed.startsWith(AI_DISPLAY_TAG) ? trimmed : `${AI_DISPLAY_TAG} ${trimmed}`;
}
