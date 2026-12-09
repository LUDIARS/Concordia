/**
 * 組織キー予算の画面で使う純関数 (表示の文・使用の割合・入力の読み取り)。
 *
 * - 使用の割合 (D7): 精算済み + 予約中を上限で割る。 USD と回数の両方に上限があれば大きいほう (先に尽きるほう) を採る。
 * - 保存で断られたときの問題 (`issues`・`detail`) を持ち主が読める文にする。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§7.2 (D7)・§11 (B7)
 */
import type { OkbAmount, OkbBodyDetail, OkbIssue, OkbLimit, OkbPeriodUsage, OkbVendor } from "./org-budget-api.js";
import { OrgBudgetApiError } from "./org-budget-api.js";

export const VENDOR_LABEL: Record<OkbVendor, string> = { anthropic: "Anthropic", openai: "OpenAI" };
const PERIOD_LABEL = { day: "日", month: "月" } as const;
const WHICH_LABEL = { verified: "確認済みの人", newcomer: "新しい依頼者" } as const;

export const fmtUsd = (usd: number): string => `${usd.toLocaleString("en-US", { minimumFractionDigits: 2, maximumFractionDigits: 4 })} USD`;
const microToUsd = (micro: number): string => fmtUsd(micro / 1_000_000);

/** 上限を短い文にする (null は「上限なし」)。 */
export function fmtLimit(limit: OkbLimit | null | undefined): string {
  if (!limit || (limit.usd === null && limit.turns === null)) return "上限なし";
  const parts = [limit.usd === null ? null : fmtUsd(limit.usd), limit.turns === null ? null : `${limit.turns.toLocaleString("en-US")} 回`];
  return parts.filter(Boolean).join("・");
}

/** 精算済みと予約中を足した使用。 */
export function usedOf(usage: OkbPeriodUsage): OkbAmount {
  return { usd: usage.settled.usd + usage.reserved.usd, turns: usage.settled.turns + usage.reserved.turns };
}

/**
 * 使用の割合 (0 以上、 1 で上限)。 上限が無ければ null。 上限が 0 の項目は、 使っていなくても 1 (呼べない) とする。
 */
export function usageRatio(used: OkbAmount, limit: OkbLimit | null | undefined): number | null {
  if (!limit) return null;
  const ratios: number[] = [];
  if (limit.usd !== null) ratios.push(limit.usd === 0 ? 1 : used.usd / limit.usd);
  if (limit.turns !== null) ratios.push(limit.turns === 0 ? 1 : used.turns / limit.turns);
  return ratios.length === 0 ? null : Math.max(...ratios);
}

/** 割合を整数の % にする (小さすぎる使用も 0% と見分けられるよう、 使っていれば 1% 以上)。 */
export function percentOf(ratio: number | null): number | null {
  if (ratio === null) return null;
  if (ratio <= 0) return 0;
  return Math.min(999, Math.max(1, Math.floor(ratio * 100)));
}

/** 本人へ伝える文 (D7: 見せるのは割合だけ。 金額・会社や組織の段の状態は含めない)。 */
export function remainingMessage(day: number | null, month: number | null): string {
  const part = (label: string, percent: number | null) => (percent === null ? `${label}は上限なし` : `${label}は上限の ${percent}% を使っています`);
  return `${part("今日", day)}、${part("今月", month)}。`;
}

/**
 * ID で人の行を探した結果を持ち主へ示す文。 鍵の読み込まれていない版があると、 その版で書いた行は見つからないので、
 * 「見つからない」を「行が無い」と言い切らない。
 */
export function describeLookup(found: number, missingVersions: readonly number[]): string {
  const head = found === 0 ? "この ID の行は見つかりませんでした。まだ相談を始めていないか、別の ID でひも付いています。" : `この ID の行が ${found} 件見つかりました。`;
  if (missingVersions.length === 0) return head;
  return `${head} ただし鍵の版 ${missingVersions.map((v) => `v${v}`).join("・")} が読み込まれていないため、その版で書いた行は探せていません。`;
}

/** 保存で断られた問題 1 つを文にする。 `companyName` は会社 ID を名前にする。 */
export function describeIssue(issue: OkbIssue, companyName: (id: string) => string = (id) => id): string {
  switch (issue.code) {
    case "invalid_value":
      return `値が正しくありません (${issue.field})`;
    case "org_month_missing":
      return `${VENDOR_LABEL[issue.vendor] ?? issue.vendor} の組織の段に月の USD の上限が要ります`;
    case "company_month_missing":
      return `${companyName(issue.companyId)} の会社の段に月の USD の上限が要ります`;
    case "reserve_exceeded":
      return `${VENDOR_LABEL[issue.vendor] ?? issue.vendor}: 子会社の月の合計 ${microToUsd(issue.subsidiaryMonthMicroUsd)} と取り置き ${microToUsd(issue.reserveMicroUsd)} が、組織の段の月 ${microToUsd(issue.orgMonthMicroUsd)} を超えます`;
    case "company_exceeds_org":
      return `${companyName(issue.companyId)} の${PERIOD_LABEL[issue.period]}の上限が、${VENDOR_LABEL[issue.vendor] ?? issue.vendor} の組織の段の${PERIOD_LABEL[issue.period]}の上限を超えます`;
    case "person_default_exceeds_company":
      return `${companyName(issue.companyId)} の${WHICH_LABEL[issue.which]}の既定 (${PERIOD_LABEL[issue.period]}) が、会社の段の上限を超えます`;
    default:
      return JSON.stringify(issue);
  }
}

function describeDetail(detail: OkbBodyDetail): string[] {
  const lines = [...(detail.formErrors ?? [])];
  for (const [field, messages] of Object.entries(detail.fieldErrors ?? {})) {
    for (const message of messages ?? []) lines.push(`${field}: ${message}`);
  }
  return lines;
}

const ERROR_LABEL: Record<string, string> = {
  invalid_config: "設定が保存の条件を満たしません",
  invalid_body: "入力の形が正しくありません",
  company_not_found: "会社が見つかりません",
  person_not_found: "人の行が見つかりません",
  link_not_found: "ひも付けが見つかりません",
  merge_same_person: "同じ行どうしはまとめられません",
  merge_company_mismatch: "別の会社の行はまとめられません",
  last_link: "最後のひも付けは分けられません",
  key_version_not_found: "その鍵の版はありません (新しい版は「有効」でだけ足せます)",
  key_not_loaded: "その版の鍵がこの管制に読み込まれていません",
  invalid_key_transition: "その状態へは切り替えられません",
  key_version_in_use: "その版のひも付けが残っています",
  invalid_requester_id: "ID の形が正しくありません (Discord は数字の ID、Slack は英大文字と数字の ID)",
  requester_key_unavailable: "依頼者の鍵が読み込まれていないため、ID で探せません",
  admin_token_required: "管理トークンが要ります",
  admin_token_mismatch: "管理トークンが違います",
  admin_token_not_configured: "Cc に管理トークンが設定されていません (CONCORDIA_ADMIN_TOKEN)",
};

/** 失敗を「見出し + 問題の一覧」にする。 */
export function describeError(error: unknown, companyName?: (id: string) => string): { title: string; items: string[] } {
  if (error instanceof OrgBudgetApiError) {
    const items = [...error.issues.map((issue) => describeIssue(issue, companyName)), ...(error.detail ? describeDetail(error.detail) : [])];
    return { title: `${ERROR_LABEL[error.code] ?? error.code} (${error.status})`, items };
  }
  return { title: error instanceof Error ? error.message : String(error), items: [] };
}

/** 入力欄の文字を上限の値にする。 空欄は null (上限なし)。 読めなければ undefined。 */
export function parseLimitValue(text: string, integer: boolean): number | null | undefined {
  const trimmed = text.trim();
  if (trimmed === "") return null;
  const value = Number(trimmed);
  if (!Number.isFinite(value) || value < 0) return undefined;
  if (integer && !Number.isInteger(value)) return undefined;
  return value;
}

export const fmtTime = (ms: number | null | undefined): string => (ms ? new Date(ms).toLocaleString("ja-JP") : "-");
