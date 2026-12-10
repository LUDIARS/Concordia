import type { Awaitable } from "../shared/awaitable.js";
import { createHash } from "node:crypto";

import type { FragmentSyncResult } from "./instruction-fragments.js";

/**
 * Discord / Slack から人間がセッションへ送った指示を Pf の仕様フラグメントへ記録する
 * (SPEC-CC-WORKPLACE 受入条件 14、2026-10-09 neco「全部入れる」)。
 * task link 経由の記録 (受入条件 7) とは独立に、指示が届いた時点で記録する。
 *
 * Pf は別サービスで、 Cc からは保存期間も削除も届かない (spec/data/log-retention.md §6.3)。
 * そのため Pf へは指示の本文だけを送り、 発言者の表示名・platform のユーザー ID・メッセージ ID は
 * 送らない。
 */
export interface HumanInject {
  sessionId: string;
  repoPath: string;
  repoOrigin: string | null;
  /** inject の source (`discord:<uid>:...` / `slack:<uid>:...`)。 */
  source: string;
  ts: number;
  text: string;
}

export interface InjectFragmentPorts {
  isPrivateConsultation(sessionId: string): Awaitable<boolean>;
  sync(input: { repo: string; origin: string | null; reference: string; title: string; body: string; privateConsultation?: boolean }): Promise<FragmentSyncResult>;
}

/**
 * 同じ配送を再送しても同じ参照になるようにする。 source にメッセージ ID まで入っている経路
 * (`<platform>:<uid>:<...>:<messageId>`) は source だけで決まり、 ID の無い経路は時刻で区別する。
 * 参照に ID を残さないよう source はハッシュにする (再送で同じ値になればよく、 元へ戻せる必要は無い)。
 */
export function injectReference(input: Pick<HumanInject, "sessionId" | "source" | "ts">): string {
  const carriesMessage = input.source.split(":").length >= 3;
  const key = carriesMessage ? input.source : `${input.source}:${input.ts}`;
  return `inject:${input.sessionId}:${createHash("sha256").update(key, "utf8").digest("hex").slice(0, 16)}`;
}

export async function syncHumanInjectFragments(ports: InjectFragmentPorts, input: HumanInject): Promise<FragmentSyncResult> {
  if (!input.repoPath.trim() || !input.text.trim()) return { state: "not_registered" };
  return ports.sync({
    repo: input.repoPath,
    origin: input.repoOrigin,
    reference: injectReference(input),
    title: "人からの指示",
    body: input.text,
    privateConsultation: await ports.isPrivateConsultation(input.sessionId),
  });
}
