/**
 * 起動時の依頼文の配送監視 (ユースケース)。
 *
 * 子の登録で監視を始め、 transcript の user 発言と Lictor の event から到達を判定する。
 * 未着は親とスレッドへ知らせて 1 回だけ送り直し、 それでも届かなければ知らせて終える。
 * 監視はプロセス内メモリで持ち、 対象がある間だけ周期処理を回す。
 *
 * @implements spec/feature/launch-brief-delivery.md §2 (INV-2, INV-3)
 */

import {
  buildLaunchBriefParentText,
  buildLaunchBriefThreadText,
  classifyLaunchBriefEvent,
  judgeLaunchBrief,
  LAUNCH_BRIEF_DEADLINE_SEC,
  LAUNCH_BRIEF_LOSS_GRACE_SEC,
  LAUNCH_BRIEF_MAX_HOLD_EXTENSIONS,
  LAUNCH_BRIEF_RESEND_HEADER,
  type LaunchBriefNotice,
} from "./delivery-policy.js";
import type { Awaitable } from "../../shared/awaitable.js";

export const LAUNCH_BRIEF_POLL_MS = 5_000;

export interface LaunchBrief {
  sessionId: string;
  parentSessionId: string | null;
  /** 再送の inject source。 Lictor の喪失 event の照合にも使う。 */
  source: string;
  text: string;
  /** 全文が `text` と異なるときの初回指示ファイル (Cc は消さない)。 */
  promptFilePath: string | null;
  /** Cc が書いた一時ファイル。 監視が後始末する。 */
  stagedFilePath: string | null;
}

export interface LaunchBriefWatchPorts {
  userTexts(sessionId: string): Awaitable<string[]>;
  /** 子が終了したか (終了した子の監視は通知せずに終える)。 */
  isEnded(sessionId: string): Awaitable<boolean>;
  /** 親へ inject できるか。 */
  isActive(sessionId: string): Awaitable<boolean>;
  readPromptFile(path: string): Promise<string | null>;
  removeFile(path: string): Promise<void>;
  postThread(sessionId: string, text: string): Promise<void>;
  injectParent(parentSessionId: string, text: string): void | Promise<void>;
  resend(sessionId: string, text: string, source: string): void;
  /** epoch 秒。 */
  now(): number;
  /** 周期処理を始め、 止める関数を返す。 */
  every(ms: number, run: () => void): () => void;
  warn(message: string): void;
}

export interface LaunchBriefWatch {
  track(brief: LaunchBrief): void;
  onEvent(sessionId: string, kind: string, payload: Record<string, unknown>): void | Promise<void>;
  sweep(): Promise<void>;
  isTracking(sessionId: string): boolean;
}

interface Tracked extends LaunchBrief {
  dueAt: number;
  resent: boolean;
  lossReason: string | null;
  holdExtensions: number;
}

export function createLaunchBriefWatch(ports: LaunchBriefWatchPorts): LaunchBriefWatch {
  const tracked = new Map<string, Tracked>();
  let stopTimer: (() => void) | null = null;
  let sweeping = false;

  const releaseFile = (entry: Tracked): void => {
    const path = entry.stagedFilePath;
    if (!path) return;
    entry.stagedFilePath = null;
    void ports.removeFile(path).catch((error: unknown) => ports.warn(`launch brief file cleanup failed: ${String(error)}`));
  };

  const finish = (entry: Tracked): void => {
    releaseFile(entry);
    if (tracked.get(entry.sessionId) === entry) tracked.delete(entry.sessionId);
    if (tracked.size === 0 && stopTimer) {
      stopTimer();
      stopTimer = null;
    }
  };

  const notify = async (entry: Tracked, notice: LaunchBriefNotice): Promise<void> => {
    // 片方の通知の失敗で、 もう片方と再送を止めない。
    try {
      await ports.postThread(entry.sessionId, buildLaunchBriefThreadText(notice));
    } catch (error) {
      ports.warn(`launch brief thread notice failed session=${entry.sessionId}: ${String(error)}`);
    }
    const parent = entry.parentSessionId;
    if (!parent || !await ports.isActive(parent)) return;
    try {
      await ports.injectParent(parent, buildLaunchBriefParentText(entry.sessionId, notice));
    } catch (error) {
      ports.warn(`launch brief parent notice failed parent=${parent}: ${String(error)}`);
    }
  };

  const judge = async (entry: Tracked): Promise<void> => {
    if (await ports.isEnded(entry.sessionId)) return finish(entry);
    const fullText = entry.promptFilePath ? await ports.readPromptFile(entry.promptFilePath) : null;
    // ファイルを読む間に event で監視が終わった / 差し替わった場合は何もしない。
    if (tracked.get(entry.sessionId) !== entry) return;
    const lossReason = entry.lossReason;
    const verdict = judgeLaunchBrief({
      userTexts: await ports.userTexts(entry.sessionId),
      briefTexts: fullText ? [entry.text, fullText] : [entry.text],
      now: ports.now(),
      dueAt: entry.dueAt,
      lossReported: lossReason !== null,
    });
    if (verdict === "wait") return;
    if (verdict === "arrived") return finish(entry);
    if (verdict === "unconfirmed") {
      await notify(entry, { kind: "unconfirmed" });
      return finish(entry);
    }
    const reason = lossReason ?? "user 発言なし";
    if (entry.resent) {
      await notify(entry, { kind: "gave_up", reason });
      return finish(entry);
    }
    // 記録先行: 送る前に再送済みにして、 次の走査で重ねて送らない。
    entry.resent = true;
    entry.lossReason = null;
    entry.dueAt = ports.now() + LAUNCH_BRIEF_DEADLINE_SEC;
    await notify(entry, { kind: "resending", reason });
    ports.resend(entry.sessionId, `${LAUNCH_BRIEF_RESEND_HEADER}${fullText ?? entry.text}`, entry.source);
  };

  const sweep = async (): Promise<void> => {
    if (sweeping) return;
    sweeping = true;
    try {
      for (const entry of [...tracked.values()]) {
        try {
          await judge(entry);
        } catch (error) {
          ports.warn(`launch brief check failed session=${entry.sessionId}: ${String(error)}`);
        }
      }
    } finally {
      sweeping = false;
    }
  };

  return {
    track(brief) {
      tracked.set(brief.sessionId, {
        ...brief,
        dueAt: ports.now() + LAUNCH_BRIEF_DEADLINE_SEC,
        resent: false,
        lossReason: null,
        holdExtensions: 0,
      });
      stopTimer ??= ports.every(LAUNCH_BRIEF_POLL_MS, () => void sweep());
    },
    async onEvent(sessionId, kind, payload) {
      const entry = tracked.get(sessionId);
      if (!entry) return;
      const signal = classifyLaunchBriefEvent(kind, payload, {
        source: entry.source, hasPromptFile: entry.promptFilePath !== null,
      });
      switch (signal.kind) {
        case "ignore":
          return;
        case "held":
          if (entry.holdExtensions >= LAUNCH_BRIEF_MAX_HOLD_EXTENSIONS) return;
          entry.holdExtensions++;
          entry.dueAt = ports.now() + LAUNCH_BRIEF_DEADLINE_SEC;
          return;
        case "fallback":
          // Lictor はファイルを読み終えている。
          releaseFile(entry);
          if (signal.notify) await notify(entry, { kind: "fallback", reason: signal.reason });
          return;
        case "lost":
          entry.lossReason = signal.reason;
          entry.dueAt = Math.min(entry.dueAt, ports.now() + LAUNCH_BRIEF_LOSS_GRACE_SEC);
          return;
        case "abandoned":
          await notify(entry, { kind: "gave_up", reason: signal.reason });
          return finish(entry);
      }
    },
    sweep,
    isTracking: (sessionId) => tracked.has(sessionId),
  };
}
