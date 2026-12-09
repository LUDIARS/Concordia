/**
 * 起動時の依頼文の配送監視を、 セッション API の実 I/O へ結ぶ (composition)。
 *
 * @implements spec/feature/launch-brief-delivery.md §2
 */

import { readFile } from "node:fs/promises";
import { createLaunchBriefWatch, type LaunchBriefWatch } from "../../control/launch-brief/delivery-watch.js";
import { createLaunchBriefFiles } from "../../control/launch-brief/prompt-file.js";
import { eventBus } from "../../events.js";
import { createChildLogger } from "../../shared/logger.js";
import type { SessionsApiDeps } from "./deps.js";
import { scheduleStartupDelivery } from "./startup-delivery.js";

export const LAUNCH_BRIEF_NOTICE_AUTHOR = "Concordia (launch-brief)";
export const LAUNCH_BRIEF_PARENT_INJECT_SOURCE = "auto:launch-brief-notice";
/** user 発言を探す transcript の先頭フレーム数。 依頼文は起動直後に現れる。 */
const SCAN_FRAMES = 1_000;

const log = createChildLogger("launch-brief");

type LaunchBriefRuntimeDeps = Pick<SessionsApiDeps, "repo" | "chat" | "transcriptLogs" | "injectReceivers">;

function userText(kind: string, payload: unknown): string | null {
  if (kind !== "text" || !payload || typeof payload !== "object") return null;
  const value = payload as { role?: unknown; text?: unknown };
  return value.role === "user" && typeof value.text === "string" ? value.text : null;
}

export function createLaunchBriefRuntime(deps: LaunchBriefRuntimeDeps): LaunchBriefWatch {
  const files = createLaunchBriefFiles();
  const now = () => Math.floor(Date.now() / 1000);

  const inject = async (sessionId: string, text: string, source: string): Promise<void> => {
    const ts = now();
    await deps.repo.appendEvent({ session_id: sessionId, ts, kind: "inject", payload: { text, source } });
    eventBus.emit({ type: "session.inject", target_session_id: sessionId, text, source, author_label: null, ts });
  };

  return createLaunchBriefWatch({
    userTexts: async (sessionId) => (await deps.transcriptLogs.listBySession(sessionId, { limit: SCAN_FRAMES }))
      .map((frame) => userText(frame.kind, frame.payload))
      .filter((text): text is string => text !== null),
    isEnded: async (sessionId) => {
      const session = await deps.repo.findSession(sessionId);
      return !session || session.status === "ended";
    },
    isActive: async (sessionId) => (await deps.repo.findSession(sessionId))?.status === "active",
    readPromptFile: (path) => readFile(path, "utf8").catch(() => null),
    removeFile: (path) => files.remove(path),
    postThread: async (sessionId, text) => {
      const message = await deps.chat.insert({
        channel: "system", session_id: sessionId, author_label: LAUNCH_BRIEF_NOTICE_AUTHOR,
        text, in_reply_to: null, is_actionable: false,
      });
      eventBus.emit({
        type: "chat.posted", message_id: message.id, channel: message.channel, session_id: message.session_id,
        author_label: message.author_label, ts: message.ts, is_actionable: false,
      });
    },
    injectParent: (parentId, text) => inject(parentId, text, LAUNCH_BRIEF_PARENT_INJECT_SOURCE),
    // 再送も受信相手を待つ。 接続が切れている間に流すと、 唯一の再送が消える。
    resend: (sessionId, text, source) => scheduleStartupDelivery({
      metadata: async (id) => (await deps.repo.findSession(id))?.metadata ?? null,
      isActive: async (id) => (await deps.repo.findSession(id))?.status === "active",
      ...(deps.injectReceivers ? { hasReceiver: (id: string) => deps.injectReceivers!.has(id) } : {}),
      warn: (message) => log.warn(message),
    }, sessionId, [() => inject(sessionId, text, source)]),
    now,
    every: (ms, run) => {
      const timer = setInterval(run, ms);
      timer.unref?.();
      return () => clearInterval(timer);
    },
    warn: (message) => log.warn(message),
  });
}
