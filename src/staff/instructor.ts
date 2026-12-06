/**
 * 注入 (inject) の指示者を決める (純関数)。
 *
 * 指示者は「誰の指示としてセッションに入ったか」。 自己申告の文字列 (「〜さんからの指示」の表示名や、
 * source に書いた権限の主張) では決めない。 決め方は次の 3 つだけ:
 *
 *   chat       … Discord / Slack の入口が gateway の認証済みの発言者 ID で作った source
 *                (`discord:<id>:…` / `slack:<id>:…`)。 その ID を env の判定器 (owner-principal.ts) で引き直す。
 *                持ち主が採用した他者の発言は、 採用した持ち主の ID で source を作るので指示者は持ち主になる。
 *   automation … Cc 自身の自動の注入 (isCcInjectSource)。 人の指示ではない。
 *   local      … それ以外 (WebUI・端末から本人が打った入力)。 本人の端末からの入力は本人の指令として数える
 *                (設計 第 6 章)。
 *
 * 注: Cc の HTTP API にはまだ利用者ごとの認証が無い (C8、 段階 3)。 API を直接叩けば chat の source を
 * 名乗れる。 ここで防げるのは表示名や権限の自己申告までで、 ID の詐称は C8 で塞ぐ。
 *
 * @implements spec/feature/conversation-hold.md §指示者の記録
 */

import { parseInjectSource } from "../shared/inject-source.js";
import { isCcInjectSource } from "../messages/cc-inject.js";
import type { InputAuthority, InputAuthorityResolver, OwnerPlatform } from "./owner-principal.js";

export type InstructorOrigin = "chat" | "automation" | "local";

export interface Instructor {
  origin: InstructorOrigin;
  /** automation は null (人の指示ではない)。 */
  authority: InputAuthority | null;
  platform: OwnerPlatform | null;
  userId: string | null;
}

export function resolveInstructor(source: string | null | undefined, resolver: InputAuthorityResolver | undefined): Instructor {
  const parsed = parseInjectSource(source);
  if (parsed.platform && parsed.userId) {
    return {
      origin: "chat",
      authority: resolver?.(parsed.platform, parsed.userId) ?? "other",
      platform: parsed.platform,
      userId: parsed.userId,
    };
  }
  if (source && isCcInjectSource(source)) return { origin: "automation", authority: null, platform: null, userId: null };
  return { origin: "local", authority: "owner", platform: null, userId: null };
}
