/**
 * 保留中の入力の置き場所 (プロセスのメモリだけ)。
 *
 * 他者の発言の本文は、 持ち主が採るか捨てるまでの間だけ持ち、 期限で消す (設計 第 7 章)。
 * DB にもファイルにも書かない。 プロセスが止まれば保留中の発言は消える (渡らない側に倒れる)。
 * 期限は呼び出しのたびと `sweep()` で刈る。 件数にも上限を置き、 溢れたら古いものから消す。
 *
 * 1 件は (platform, チャンネル, メッセージ) で引く。 持ち主はその発言への返信 (Slack はスレッド返信) で
 * 採用・破棄するので、 返信先のメッセージ ID がそのまま鍵になる。
 *
 * @implements spec/feature/conversation-hold.md §保存期間
 */

import type { InputAuthority, OwnerPlatform } from "../staff/owner-principal.js";

/** 採用したときの渡し先。 セッションへの注入か、 連合の拠点への転送か。 */
export type HeldInputTarget =
  | { kind: "session"; sessionId: string }
  | { kind: "federation" };

export interface HeldInput {
  platform: OwnerPlatform;
  channelId: string;
  messageId: string;
  target: HeldInputTarget;
  /** 発言者 (gateway が認証した ID)。 */
  authorId: string;
  authorLabel: string;
  authority: InputAuthority;
  text: string;
  /** 本文に添えられていた添付の件数 (添付そのものは保存しない)。 */
  attachmentCount: number;
  heldAt: number;
  expiresAt: number;
}

export type HeldInputDraft = Omit<HeldInput, "heldAt" | "expiresAt">;

export interface HeldInputStore {
  hold(draft: HeldInputDraft): HeldInput;
  find(platform: OwnerPlatform, channelId: string, messageId: string): HeldInput | null;
  /** 取り出して消す (採用・破棄)。 無い・期限切れなら null。 */
  take(platform: OwnerPlatform, channelId: string, messageId: string): HeldInput | null;
  /** 期限の過ぎたものを消し、 消した件数を返す。 */
  sweep(): number;
  size(): number;
}

export const DEFAULT_HELD_INPUT_TTL_MS = 24 * 60 * 60 * 1000;
export const DEFAULT_HELD_INPUT_LIMIT = 500;
/** 発言が無くても期限切れを刈る間隔 (Bot がタイマーで `sweep()` を呼ぶ)。 */
export const HELD_INPUT_SWEEP_INTERVAL_MS = 10 * 60 * 1000;
/** 1 件の本文の上限。 注入の上限 (4000 字) に枠の文言を足しても収まる長さ。 */
export const HELD_INPUT_MAX_TEXT = 3000;

function keyOf(platform: OwnerPlatform, channelId: string, messageId: string): string {
  return `${platform}\u0000${channelId}\u0000${messageId}`;
}

export function createHeldInputStore(options: {
  ttlMs?: number;
  limit?: number;
  now?: () => number;
} = {}): HeldInputStore {
  const ttlMs = options.ttlMs && options.ttlMs > 0 ? options.ttlMs : DEFAULT_HELD_INPUT_TTL_MS;
  const limit = options.limit && options.limit > 0 ? options.limit : DEFAULT_HELD_INPUT_LIMIT;
  const now = options.now ?? Date.now;
  const entries = new Map<string, HeldInput>();

  const sweep = (): number => {
    const at = now();
    let removed = 0;
    for (const [key, entry] of entries) {
      if (entry.expiresAt <= at) {
        entries.delete(key);
        removed += 1;
      }
    }
    return removed;
  };

  const find = (platform: OwnerPlatform, channelId: string, messageId: string): HeldInput | null => {
    sweep();
    return entries.get(keyOf(platform, channelId, messageId)) ?? null;
  };

  return {
    hold(draft) {
      sweep();
      const heldAt = now();
      const entry: HeldInput = {
        ...draft,
        text: Array.from(draft.text).slice(0, HELD_INPUT_MAX_TEXT).join(""),
        heldAt,
        expiresAt: heldAt + ttlMs,
      };
      const key = keyOf(draft.platform, draft.channelId, draft.messageId);
      entries.delete(key);
      entries.set(key, entry);
      while (entries.size > limit) entries.delete(entries.keys().next().value!);
      return entry;
    },
    find,
    take(platform, channelId, messageId) {
      const entry = find(platform, channelId, messageId);
      if (entry) entries.delete(keyOf(platform, channelId, messageId));
      return entry;
    },
    sweep,
    size() {
      sweep();
      return entries.size;
    },
  };
}
