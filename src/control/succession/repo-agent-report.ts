/**
 * リポ担当 (子) の判断待ち・完了境界の待機を親へ報告するかの判定 (純関数)。
 *
 * 子への依頼文は「完了・判断待ちは親へ報告される」と約束する (§3.4 の 3)。 終了 (session.ended) だけで
 * 報告すると、 判断待ちで止まった子は外から無反応に見える。 監視の走査ごとにこの判定を呼び、
 * 子が待機に入った発言を 1 回だけ親へ届ける。
 *
 * - 同じ発言は二重に送らない: 子 metadata `repo_agent_report.last_key` に送った発言の鍵を残す。
 * - 親が畳まれていれば送らない (結果は子のチャンネルに残る)。
 * - 判断待ちは完了境界より優先して表示する (親が返事をすべき状態なので)。
 *
 * @implements spec/feature/session-auto-succession.md §3.4 (5. 報告), INV-1
 */

export const REPO_AGENT_REPORT_METADATA_KEY = "repo_agent_report";

export type ChildReportKind = "awaiting_human" | "idle";

export interface AssistantFrame {
  ts: number;
  text: string;
}

export interface ChildReportInput {
  childActive: boolean;
  parentActive: boolean;
  /** 完了境界の後に静かな時間が続いている (§4.1)。 */
  idle: boolean;
  /** 人間 (親) の返事を待っている (awaiting-human)。 */
  awaitingHuman: boolean;
  lastFrame: AssistantFrame | null;
  lastReportedKey: string | null;
}

export type ChildReportDecision =
  | { action: "report"; kind: ChildReportKind; key: string; text: string }
  | { action: "skip"; reason: "child_inactive" | "parent_inactive" | "working" | "no_message" | "already_reported" };

/** FNV-1a 32bit。 鍵の衝突は「同じ ts で別文面」のときだけ問題になるので短いハッシュで足りる。 */
function fnv1a(text: string): string {
  let hash = 0x811c9dc5;
  for (let i = 0; i < text.length; i++) {
    hash ^= text.charCodeAt(i);
    hash = Math.imul(hash, 0x01000193) >>> 0;
  }
  return hash.toString(16).padStart(8, "0");
}

/** 発言の鍵 (frame の時刻と本文のハッシュ)。 */
export function reportKeyOf(frame: AssistantFrame): string {
  return `${frame.ts}:${fnv1a(frame.text)}`;
}

export function readLastReportedKey(metadata: Record<string, unknown>): string | null {
  const value = metadata[REPO_AGENT_REPORT_METADATA_KEY];
  if (!value || typeof value !== "object" || Array.isArray(value)) return null;
  const key = (value as Record<string, unknown>).last_key;
  return typeof key === "string" && key ? key : null;
}

export function reportMetadata(key: string, kind: ChildReportKind, at: number): Record<string, unknown> {
  return { last_key: key, kind, at };
}

export function decideChildReport(input: ChildReportInput): ChildReportDecision {
  if (!input.childActive) return { action: "skip", reason: "child_inactive" };
  if (!input.idle && !input.awaitingHuman) return { action: "skip", reason: "working" };
  if (!input.parentActive) return { action: "skip", reason: "parent_inactive" };
  const frame = input.lastFrame;
  if (!frame || !frame.text.trim()) return { action: "skip", reason: "no_message" };
  const key = reportKeyOf(frame);
  if (key === input.lastReportedKey) return { action: "skip", reason: "already_reported" };
  return { action: "report", kind: input.awaitingHuman ? "awaiting_human" : "idle", key, text: frame.text };
}
