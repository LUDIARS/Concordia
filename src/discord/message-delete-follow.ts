/**
 * Discord で発言が消されたら、中央 (Cc の DB) に保存したその発言の本文も消す
 * (分散実行設計 v0.3 第 1 部 §7、spec/data/log-retention.md §4)。
 *
 * - `MessageDelete` (1 件) と `MessageDeleteBulk` (モデレーターの一括削除) を受ける。どちらも
 *   `GuildMessages` intent の範囲で、`Partials.Message` があるのでキャッシュに無い発言でも届く
 *   (src/discord/gateway-pool.ts、intent の追加は要らない)。
 * - 消すのは本文だけで、行 (時刻・種別・参照) は残す。誰が消したかは Discord が教えないので見ない。
 * - Bot 自身の投稿が消された場合も同じ口を通る。人の発言の本文が無ければ何も変わらない。
 *
 * ingress (src/discord/ingress.ts) とは別ファイルに置く。ingress は受け付けの経路で、こちらは
 * 保存した本文の後始末という別の責務のため。
 *
 * SRP: Discord のイベントを受けて消去の port を呼ぶだけ。SQL は PersonalDataRepo。
 */

import { Events, type Client, type Message, type PartialMessage } from "discord.js";

import type { MessageRedactionCounts } from "../db/personal-data-repo.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface DeletedMessages {
  readonly guildId: string | null;
  readonly channelId: string;
  readonly messageIds: readonly string[];
}

export interface MessageDeleteFollowDeps {
  /** この Bot が受け持つ guild か (本社 / 子会社の論理 runtime ごと)。 */
  readonly inScope: (guildId: string | null | undefined) => boolean;
  readonly isStopped: () => boolean;
  readonly redact: (input: { channelId: string; messageIds: readonly string[] }) => Awaitable<MessageRedactionCounts>;
  readonly log: { info(message: string): void; warn(message: string): void };
}

type DeletedMessage = Pick<Message | PartialMessage, "id" | "channelId" | "guildId">;

/** 1 件削除のイベントを、消去の単位 (チャンネルと発言 ID の組) に直す。 */
export function fromSingleDelete(message: DeletedMessage): DeletedMessages {
  return { guildId: message.guildId ?? null, channelId: message.channelId, messageIds: [message.id] };
}

/** 一括削除のイベントを、チャンネルごとの消去の単位に直す (一括削除は 1 チャンネルに限られるが、念のため分ける)。 */
export function fromBulkDelete(messages: Iterable<DeletedMessage>): DeletedMessages[] {
  const byChannel = new Map<string, { guildId: string | null; ids: string[] }>();
  for (const message of messages) {
    const entry = byChannel.get(message.channelId) ?? { guildId: message.guildId ?? null, ids: [] };
    entry.ids.push(message.id);
    byChannel.set(message.channelId, entry);
  }
  return [...byChannel.entries()].map(([channelId, entry]) => ({ guildId: entry.guildId, channelId, messageIds: entry.ids }));
}

function totalOf(counts: MessageRedactionCounts): number {
  return counts.chat_messages + counts.session_messages + counts.session_events + counts.conversation_inputs;
}

/** 消去を 1 単位ぶん行う。受け持ち外・停止中は何もしない。失敗は投げずにログへ出す (Gateway の購読を止めない)。 */
export async function followDeletedMessages(deps: MessageDeleteFollowDeps, deleted: DeletedMessages): Promise<MessageRedactionCounts | null> {
  if (deps.isStopped() || !deps.inScope(deleted.guildId) || deleted.messageIds.length === 0) return null;
  try {
    const counts = await deps.redact({ channelId: deleted.channelId, messageIds: deleted.messageIds });
    // 件数だけを出す。発言 ID と本文は出さない。
    if (totalOf(counts) > 0) {
      deps.log.info(
        `message-delete: redacted channel=${deleted.channelId} messages=${deleted.messageIds.length} `
        + `chat=${counts.chat_messages} session_messages=${counts.session_messages} `
        + `session_events=${counts.session_events} conversation_inputs=${counts.conversation_inputs}`,
      );
    }
    return counts;
  } catch (error) {
    deps.log.warn(`message-delete: redaction failed channel=${deleted.channelId}: ${(error as Error).message}`);
    return null;
  }
}

/** Client に削除イベントの購読を張る。戻り値で外す。 */
export function attachMessageDeleteFollow(
  client: Pick<Client, "on" | "off">,
  deps: MessageDeleteFollowDeps,
): () => void {
  const onDelete = (message: Message | PartialMessage): void => {
    // 失敗は followDeletedMessages の中でログへ落ちる (投げない)。
    void followDeletedMessages(deps, fromSingleDelete(message));
  };
  const onBulkDelete = (messages: ReadonlyMap<string, Message | PartialMessage>): void => {
    for (const deleted of fromBulkDelete(messages.values())) void followDeletedMessages(deps, deleted);
  };
  client.on(Events.MessageDelete, onDelete);
  client.on(Events.MessageBulkDelete, onBulkDelete);
  return () => {
    client.off(Events.MessageDelete, onDelete);
    client.off(Events.MessageBulkDelete, onBulkDelete);
  };
}
