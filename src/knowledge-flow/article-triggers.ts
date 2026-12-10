/**
 * 記事の受付を起動する 2 つの入口 (spec/feature/slack-knowledge-flow.md KF-9 / KF-10)。
 * 受け付けた後の台帳・返信・分析はどちらも同じ。
 */
import type { DbPort } from "../db/port/types.js";
import type { ArticleEvent } from "./slack-article.js";
import { createArticleInbox, type ArticleInbox } from "./slack-receipt.js";

/** 監視チャンネルの投稿・編集の自動受付。 設定がオフの間は何も受け付けない (KF-10)。 */
export function createAutoArticleInbox(
  db: DbPort,
  scopes: readonly string[],
  watches: (team: string, channel: string) => boolean,
  enabled: () => boolean,
): ArticleInbox {
  const inbox = createArticleInbox(db, scopes, watches);
  return async (...receipt) => {
    if (enabled()) await inbox(...receipt);
  };
}

/** 📚 を付けられた投稿。 `thread` は結果を返すスレッドの識別子。 */
export interface RequestedArticlePost {
  team: string;
  channel: string;
  ts: string;
  thread?: string;
  text: string;
  user?: string;
  botId?: string;
}

/**
 * 📚 で指定された投稿の受付 (KF-9)。 監視登録は要らない。 同じ投稿に何度付けても、
 * 自動受付で受け付け済みでも、受付と返信は増えない。
 */
export function createRequestedArticleInbox(db: DbPort) {
  const inbox = createArticleInbox(db, [], () => true);
  return async (post: RequestedArticlePost, botUser: string | null): Promise<void> => {
    const event: ArticleEvent = {
      channel: post.channel, ts: post.ts, thread_ts: post.thread,
      text: post.text, user: post.user, bot_id: post.botId,
    };
    await inbox(post.team, "reaction:" + post.ts, event, botUser, { oncePerMessage: true });
  };
}
