/**
 * Lictor の inject 不達・起動保留の session event を、 セッションの Discord スレッドへ知らせる配線。
 *
 * 判定と文面は control/lictor-inject-notice.ts (純関数)。 ここは metadata への記録 (記録先行) と
 * system 投稿 (session_id 付きの system 投稿は egress がセッションのスレッドへ送る) だけを行う。
 *
 * @implements spec/feature/lictor-inject-notice.md
 */

import type { ChatRepo } from "../../db/chat-repo.js";
import type { SessionsRepo } from "../../db/sessions-repo.js";
import {
  buildLictorInjectNoticeText,
  claimLictorInjectNotice,
  isLictorInjectNoticeKind,
} from "../../control/lictor-inject-notice.js";

export const LICTOR_INJECT_NOTICE_AUTHOR = "Concordia (inject)";

export interface LictorInjectNoticeDeps {
  repo: Pick<SessionsRepo, "updateMetadata">;
  chat: Pick<ChatRepo, "insert">;
  announce(message: Awaited<ReturnType<ChatRepo["insert"]>>): void;
}

/** 知らせたら true。 対象外の kind・抑止期間内なら false。 */
export async function applyLictorInjectNoticeEvent(
  deps: LictorInjectNoticeDeps,
  sessionId: string,
  kind: string,
  payload: Record<string, unknown>,
  nowSec: number,
): Promise<boolean> {
  if (!isLictorInjectNoticeKind(kind)) return false;
  let claimed = false;
  await deps.repo.updateMetadata(sessionId, (current) => {
    const next = claimLictorInjectNotice(current, kind, nowSec);
    if (!next) return current;
    claimed = true;
    return next;
  });
  if (!claimed) return false;
  deps.announce(await deps.chat.insert({
    channel: "system",
    session_id: sessionId,
    author_label: LICTOR_INJECT_NOTICE_AUTHOR,
    text: buildLictorInjectNoticeText(kind, payload),
    in_reply_to: null,
    is_actionable: false,
  }));
  return true;
}
