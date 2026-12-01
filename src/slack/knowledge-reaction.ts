/**
 * Slack の 📚 (`books`) リアクションを記事の受付へ渡す受け口 (spec/feature/slack-knowledge-flow.md KF-9)。
 */
import type { RequestedArticlePost } from "../knowledge-flow/article-triggers.js";
import { KNOWLEDGE_INTAKE_SLACK_REACTION } from "../platform/reaction-workflow-knowledge.js";

export interface SlackKnowledgeReactionEvent {
  user?: string;
  reaction?: string;
  item?: { type?: string; channel?: string; ts?: string };
}

export interface SlackReactedMessage {
  ts?: string;
  thread_ts?: string;
  text?: string;
  user?: string;
  bot_id?: string;
  subtype?: string;
}

export interface SlackKnowledgeReactionDeps {
  receive: (post: RequestedArticlePost, botUser: string | null) => void;
  botUserId: string | null;
  /** `ts` の投稿を含む応答。 スレッドの返信を指すときは親も混ざる。 */
  fetchMessages: (channel: string, ts: string) => Promise<readonly SlackReactedMessage[]>;
  /** 押した人が取り込みを指示できるか。 未注入は deny (fail-closed)。 */
  isIntakeUserAllowed?: (userId: string) => boolean;
  recordStaffAccess?: (input: { userId: string }) => void;
  log: (message: string) => void;
}

export function isSlackKnowledgeReaction(event: SlackKnowledgeReactionEvent): boolean {
  return (event.reaction ?? "").split("::")[0] === KNOWLEDGE_INTAKE_SLACK_REACTION && event.item?.type === "message";
}

/** 例外は「受付を確定できなかった」ことを表す。 呼び出し側は受領応答を返さない (KF-1)。 */
export async function receiveSlackKnowledgeReaction(
  deps: SlackKnowledgeReactionDeps,
  team: string | undefined,
  event: SlackKnowledgeReactionEvent,
): Promise<void> {
  const { channel, ts } = event.item ?? {};
  if (!team || !channel || !ts || !event.user || event.user === deps.botUserId) return;
  deps.recordStaffAccess?.({ userId: event.user });
  if (deps.isIntakeUserAllowed?.(event.user) !== true) {
    deps.log(`knowledge reaction ignored unauthorized user=${event.user}`);
    return;
  }
  const message = (await deps.fetchMessages(channel, ts)).find((candidate) => candidate.ts === ts);
  if (!message) {
    deps.log(`knowledge reaction ignored; message not found channel=${channel}`);
    return;
  }
  if (message.bot_id || message.subtype === "bot_message") return;
  deps.receive({
    team, channel, ts,
    thread: message.thread_ts,
    text: message.text ?? "",
    user: message.user,
  }, deps.botUserId);
}
