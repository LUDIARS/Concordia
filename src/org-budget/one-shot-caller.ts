/**
 * Cc 自身のワンショットの呼び出し元の検査 (純関数)。
 *
 * 組織キーのワンショット (`claude -p --bare`・`codex exec` を組織名義の API キーで動かす単発の呼び出し) は、
 * Cc 自身の推論 (分類・要約・題名付け・判定・巡回の文章など) にだけ使い、「Cc 自身」の枠で予約・精算する。
 * 組織の外の依頼者の依頼を代行させない (CC-OKB-INV-11。 依頼者の相談は相談 API だけで受ける)。
 *
 * そのため呼び出し元は「Cc 自身」と目的の名前だけを名乗れる。 依頼者・人・会社・セッションを持ち込む形 (人の段で数える形) は
 * 受けない。 型で閉じたうえで、 JS から型を外して渡された値もここで断る (fail-closed)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2・CC-OKB-INV-11
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT) §10
 */

/** ワンショットの呼び出し元。 Cc 自身の推論だけ。 */
export interface OneShotCaller {
  kind: "cc-self";
  /** 目的の名前 (例 `rules`・`patrol`・`title`)。 台帳には書かず、 ログと止めた理由の確かめにだけ使う。 */
  purpose: string;
}

/** 目的の名前の形 (小文字の英数字・`-`・`:`、 64 文字まで)。 依頼者の ID や本文を名前に入れさせない。 */
export const ONE_SHOT_PURPOSE_PATTERN = /^[a-z0-9][a-z0-9:-]{0,63}$/;

/** 目的を書かない呼び出し元の名前。 */
export const DEFAULT_ONE_SHOT_PURPOSE = "one-shot";

export type CallerCheck =
  | { ok: true; caller: OneShotCaller }
  | { ok: false; reason: "not_self_inference"; detail: string };

const ALLOWED_KEYS: ReadonlySet<string> = new Set(["kind", "purpose"]);

function refuse(detail: string): CallerCheck {
  return { ok: false, reason: "not_self_inference", detail };
}

/**
 * 呼び出し元が Cc 自身の推論かを確かめる。 `kind` が `cc-self` で、 目的の名前が形に合い、 ほかの項目
 * (依頼者・人・会社・セッションなど) を持たないときだけ通す。
 */
export function checkSelfInferenceCaller(caller: unknown): CallerCheck {
  if (typeof caller !== "object" || caller === null || Array.isArray(caller)) return refuse("caller_missing");
  const record = caller as Record<string, unknown>;
  const extra = Object.keys(record).filter((key) => !ALLOWED_KEYS.has(key));
  if (extra.length > 0) return refuse(`caller_has_foreign_fields:${extra.sort().join(",")}`);
  if (record.kind !== "cc-self") return refuse("caller_not_cc_self");
  if (typeof record.purpose !== "string" || !ONE_SHOT_PURPOSE_PATTERN.test(record.purpose)) return refuse("purpose_malformed");
  return { ok: true, caller: { kind: "cc-self", purpose: record.purpose } };
}

/** 目的の名前から呼び出し元を作る (省けば DEFAULT_ONE_SHOT_PURPOSE)。 */
export function selfCaller(purpose?: string | null): OneShotCaller {
  return { kind: "cc-self", purpose: purpose?.trim() || DEFAULT_ONE_SHOT_PURPOSE };
}
