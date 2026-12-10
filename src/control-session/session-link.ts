/**
 * 管制のまとめ・側セッション・API から、判断が要るセッションへ飛ぶリンクを組み立てる (純関数)。
 *
 * 2026-11-21 neco 指示「判断が必要なものについて管制から各セッションへリンクを貼って飛べるようにする」。
 *
 * - 未回答の質問カードがあれば、そのカードのメッセージ URL を優先する (`humanTodoQuestionLink`)。
 * - 無ければセッションの Discord チャンネル/スレッドの URL `https://discord.com/channels/<guild>/<channel>`。
 * - guild は対応表の scope で決める ('' = 本社、`sub:<id>` = 子会社)。id が snowflake でなければ null。
 * - 引けないとき・照会が例外を投げたときはリンク無し (null)。まとめの投稿や API を止めない。
 *
 * @implements spec/feature/control-session.md §10 判断待ちのセッションへのリンク
 */
import type { ControlBoardRow } from "./board-repo.js";
import {
  humanTodoQuestionLink,
  type HumanTodoQuestionCard,
  type HumanTodoQuestionLinkDeps,
} from "../control/human-todo-question-link.js";

const DISCORD_SNOWFLAKE = /^\d{17,20}$/;
const SUBSIDIARY_SCOPE_PREFIX = "sub:";

export type ControlBoardRowWithLink = ControlBoardRow & { link?: string | null };

/** チャンネル/スレッドの対応表の行 (scope: '' = 本社、`sub:<id>` = 子会社)。 */
type SessionChannelRef = { channel_id: string; scope: string };

export interface ControlSessionLinkDeps extends Omit<HumanTodoQuestionLinkDeps, "sessionChannel" | "subsidiaryGuildId"> {
  /** 子会社の guild (DB の口で読む)。 */
  subsidiaryGuildId: (subsidiaryId: string) => Promise<string | null>;
  /** そのセッションの最新の未回答の質問カード (無ければ null)。 */
  latestUnansweredQuestion: (sessionId: string) => Promise<HumanTodoQuestionCard | null>;
  /** セッションの Discord チャンネル/スレッドと、その scope。 */
  sessionChannel: (sessionId: string) => Promise<SessionChannelRef | null>;
}

/** scope ('' = 本社、`sub:<id>` = 子会社) の guild。 */
async function guildOf(deps: ControlSessionLinkDeps, scope: string): Promise<string | null> {
  return scope.startsWith(SUBSIDIARY_SCOPE_PREFIX)
    ? deps.subsidiaryGuildId(scope.slice(SUBSIDIARY_SCOPE_PREFIX.length))
    : deps.hqGuildId();
}

export type SessionLinkResolver = (sessionId: string) => Promise<string | null>;

/** 質問カードのメッセージ URL を優先し、無ければセッションのチャンネル/スレッドの URL。 */
export async function controlSessionLink(deps: ControlSessionLinkDeps, sessionId: string): Promise<string | null> {
  const card = await deps.latestUnansweredQuestion(sessionId);
  if (card) {
    // カードの組み立ては純関数のまま、 対応表の行だけ先に読んで渡す。
    const cardChannel = await deps.sessionChannel(card.session_id);
    const cardGuild = cardChannel ? await guildOf(deps, cardChannel.scope) : null;
    const cardLink = humanTodoQuestionLink({
      sessionChannel: () => cardChannel,
      hqGuildId: () => cardGuild,
      subsidiaryGuildId: () => cardGuild,
    }, card);
    if (cardLink) return cardLink;
  }
  const channel = await deps.sessionChannel(sessionId);
  if (!channel) return null;
  const guildId = await guildOf(deps, channel.scope);
  if (!isSnowflake(guildId) || !isSnowflake(channel.channel_id)) return null;
  return `https://discord.com/channels/${guildId}/${channel.channel_id}`;
}

/** 例外をリンク無しにして警告ログに残す。無ければ常に null を返す解決器。 */
export function safeLinkResolver(
  resolve: SessionLinkResolver | undefined,
  log: { warn(message: string): void },
): SessionLinkResolver {
  if (!resolve) return async () => null;
  return async (sessionId) => {
    try {
      return (await resolve(sessionId)) ?? null;
    } catch (error) {
      log.warn(`control session link failed (${sessionId}): ${String(error)}`);
      return null;
    }
  };
}

/** ボードの行にリンクを添える。リンクが引けない行は link: null。 */
export async function withSessionLinks(rows: readonly ControlBoardRow[], linkOf: SessionLinkResolver): Promise<ControlBoardRowWithLink[]> {
  return await Promise.all(rows.map(async (row) => ({ ...row, link: await linkOf(row.session_id) })));
}

function isSnowflake(value: string | null | undefined): value is string {
  return typeof value === "string" && DISCORD_SNOWFLAKE.test(value);
}
