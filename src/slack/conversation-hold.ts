/**
 * Slack のセッションチャンネルへの発言の保留と、 持ち主のスレッド返信による採用・破棄。
 *
 * 判定は Discord と同じ純関数 (src/conversation-hold/hold-policy.ts) を使う。
 *   - セッションチャンネルのトップレベル発言: 持ち主は渡す。 許可した相手は別アカウントのセッションだけ渡し、
 *     個人契約なら保留 (D8)。 それ以外は保留し、 その発言のスレッドに「保留しました」と返す。
 *   - 保留した発言のスレッドへの持ち主の返信「採用」: 本文を発言者を明記した枠に入れ、 持ち主の指示として
 *     セッションへ渡す (source は返信した持ち主の ID)。 「破棄」で捨てる。
 *
 * 発言者は Socket Mode のイベントの user (Slack が認証した ID) で判定する。
 *
 * @implements spec/feature/conversation-hold.md
 */

import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import {
  HELD_INPUT_DISCARDED_REPLY,
  HELD_INPUT_MISSING_REPLY,
  HELD_INPUT_REPLY,
  decideConversationInput,
  inputAuthorityOf,
  parseHoldCommand,
  type SessionAccount,
} from "../conversation-hold/hold-policy.js";
import type { HeldInputStore } from "../conversation-hold/held-input-store.js";
import { buildAdoptedInputText } from "../conversation-hold/adopted-input-frame.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface SlackHoldEvent {
  user?: string;
  channel?: string;
  ts?: string;
  thread_ts?: string;
  subtype?: string;
  bot_id?: string;
  text?: string;
}

export interface SlackConversationHoldDeps {
  store: HeldInputStore;
  inputAuthority?: InputAuthorityResolver;
  /** セッションの契約の印。 未注入は personal (安全側)。 */
  sessionAccount?: (sessionId: string) => SessionAccount | Promise<SessionAccount>;
  isSessionActive: (sessionId: string) => Awaitable<boolean>;
  resolveName: (userId: string) => Promise<string>;
  /** スレッドへ返事を書く。 */
  postThreadReply: (channel: string, threadTs: string, text: string) => Promise<void>;
  /** セッションへ渡す。 届いたら true。 */
  inject: (input: { sessionId: string; text: string; source: string; authorLabel: string }) => Promise<boolean>;
  /** 渡せたあとの受領 ✅ の予約 (Discord と同じ契約)。 */
  onInjected?: (sessionId: string, channel: string, ts: string) => void;
  log: { info: (message: string) => void; warn: (message: string) => void };
}

export interface SlackConversationHold {
  /** 保留した発言のスレッドへの持ち主の「採用」「破棄」を処理したら true (以後の経路へ流さない)。 */
  handleThreadCommand(event: SlackHoldEvent): Promise<boolean>;
  /** セッションへの発言を渡すか保留するか。 保留したら "held" (返事も書く)。 */
  gateSessionMessage(event: SlackHoldEvent, sessionId: string, text: string): Promise<"deliver" | "held">;
}

export function createSlackConversationHold(deps: SlackConversationHoldDeps): SlackConversationHold {
  const reply = async (channel: string, threadTs: string, text: string): Promise<void> => {
    await deps.postThreadReply(channel, threadTs, text)
      .catch((e) => deps.log.warn(`conversation-hold: reply failed channel=${channel}: ${(e as Error).message}`));
  };

  return {
    async handleThreadCommand(event) {
      const { user, channel, ts, thread_ts: threadTs } = event;
      if (!user || !channel || !ts || !threadTs || event.subtype || event.bot_id) return false;
      if (inputAuthorityOf(deps.inputAuthority, "slack", user) !== "owner") return false;
      const command = parseHoldCommand(event.text ?? "");
      if (!command) return false;
      const held = deps.store.take("slack", channel, threadTs);
      if (!held) {
        // 期限切れ・採用済み。 スレッド返信はもともとセッションへ渡さないので、 その旨だけ返す。
        await reply(channel, threadTs, HELD_INPUT_MISSING_REPLY);
        return true;
      }
      if (command === "discard") {
        deps.log.info(`conversation-hold: discarded channel=${channel} ts=${threadTs}`);
        await reply(channel, threadTs, HELD_INPUT_DISCARDED_REPLY);
        return true;
      }
      if (held.target.kind !== "session" || !await deps.isSessionActive(held.target.sessionId)) {
        await reply(channel, threadTs, "セッションが終わっているため渡せませんでした。");
        return true;
      }
      const sessionId = held.target.sessionId;
      const injected = await deps.inject({
        sessionId,
        text: buildAdoptedInputText(held),
        source: `slack:${user}:${ts}`,
        authorLabel: await deps.resolveName(user),
      });
      deps.log.info(`conversation-hold: adopted session=${sessionId} channel=${channel} ts=${threadTs} injected=${injected}`);
      if (injected) deps.onInjected?.(sessionId, channel, ts);
      else await reply(channel, threadTs, "採用した発言をセッションへ渡せませんでした。少し待ってから採用し直してください。");
      return true;
    },

    async gateSessionMessage(event, sessionId, text) {
      const authority = inputAuthorityOf(deps.inputAuthority, "slack", event.user ?? "");
      const account = (await deps.sessionAccount?.(sessionId)) ?? "personal";
      if (decideConversationInput({ authority, account }) === "deliver") return "deliver";
      if (!event.user || !event.channel || !event.ts) return "held";
      deps.store.hold({
        platform: "slack",
        channelId: event.channel,
        messageId: event.ts,
        target: { kind: "session", sessionId },
        authorId: event.user,
        authorLabel: await deps.resolveName(event.user),
        authority,
        text,
        attachmentCount: 0,
      });
      deps.log.info(`conversation-hold: held session=${sessionId} channel=${event.channel} ts=${event.ts} authority=${authority}`);
      await reply(event.channel, event.ts, HELD_INPUT_REPLY);
      return "held";
    },
  };
}
