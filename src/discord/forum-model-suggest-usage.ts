/**
 * forum-model-suggest.ts へ渡す rate-limit 残量の取得 (I/O 側)。
 *
 * codex は `codex app-server` の rateLimits (codex-rate-limits.ts、4 分キャッシュ)、
 * claude は fetchClaudeUsage (claude-usage.ts。 資格情報ファイルを読む経路は 2026-12-06 に撤去し、
 * 別アカウントの API 応答から取れるまで常に null)。 どちらも best-effort で、
 * 取れなければ null を渡し、サジェスト側が既定 (Claude / Opus) に倒す。
 *
 * Fable の使用量: 旧実装は使用量 API の `limits[]` (kind weekly_scoped / scope.model "Fable") を
 * 一次ソースにしていた (2026-09-03 実測: 全体 57% に対し Fable 90% と別枠)。 撤去後は取れない。 transcript_logs (Lictor の
 * raw frame) はキー名しか持たず model id も usage も載らないため、そこからは取れない。
 *
 * @implements spec/feature/subsidiary-delegation.md §3.1
 */

import {
  collectForumModelUsage,
  type ForumModelUsageDeps,
} from "../delegation/forum-model-usage.js";
export {
  collectForumModelUsage,
  type ForumModelUsageDeps,
  type ForumModelUsageSnapshot,
} from "../delegation/forum-model-usage.js";
import { suggestForumModel, type ForumModelSuggestion } from "../delegation/forum-model-suggest.js";
import type { ForumModelChoice } from "./forum-spawn.js";

/** 残量を集めてサジェストまで一気に行う (bot.ts の質問カード掲出から呼ぶ)。 */
export async function suggestForumModelFromUsage(input: {
  title: string;
  body: string;
  choices: readonly ForumModelChoice[];
  log: ForumModelUsageDeps["log"];
  nowSec?: number;
}): Promise<ForumModelSuggestion | null> {
  const usage = await collectForumModelUsage({ log: input.log });
  return suggestForumModel({
    title: input.title,
    body: input.body,
    choices: input.choices,
    codexWeekly: usage.codexWeekly,
    claudeWeekly: usage.claudeWeekly,
    fableUsedPct: usage.fableUsedPct,
    nowSec: input.nowSec ?? Math.floor(Date.now() / 1000),
  });
}
