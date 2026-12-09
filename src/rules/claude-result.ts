/**
 * `claude -p --output-format json` の出力から result の出来事を取り出し、 呼び出し元へ返す文と結果を決める。
 *
 * 組織キー予算の精算に usage が要るので、 文だけの出力 (text) ではなく result の出来事 (json) で受ける
 * (spec/feature/separate-account-one-shot.md §10.3)。 呼び出し元へは今までどおり最後の回答の文だけを返す。
 * 出力が result の形でなければ (古い CLI・途中で切れた出力)、 出力をそのまま返し、 usage は分からないものとする。
 */

export interface ClaudeResultEvent {
  type: "result";
  subtype?: string;
  is_error?: boolean;
  result?: unknown;
  errors?: unknown;
  [key: string]: unknown;
}

function asResult(value: unknown): ClaudeResultEvent | null {
  return typeof value === "object" && value !== null && (value as { type?: unknown }).type === "result" ? value as ClaudeResultEvent : null;
}

/** 出力全体が 1 つの JSON (json) か、 行ごとの JSON (stream-json) の最後の result を返す。 無ければ null。 */
export function parseClaudeResultEvent(stdout: string): ClaudeResultEvent | null {
  const trimmed = stdout.trim();
  if (!trimmed) return null;
  try {
    const whole = asResult(JSON.parse(trimmed));
    if (whole) return whole;
  } catch {
    // 行ごとに見る。
  }
  for (const line of trimmed.split("\n").reverse()) {
    try {
      const event = asResult(JSON.parse(line));
      if (event) return event;
    } catch {
      // JSON でない行 (起動の前置きの通知など) は result ではない。
    }
  }
  return null;
}

export interface ClaudeJsonOutcome {
  ok: boolean;
  /** 呼び出し元へ返す文 (最後の回答)。 */
  stdout: string;
  /** 失敗のときに stderr へ足す文。 */
  errorText: string;
  event: ClaudeResultEvent | null;
}

/** json の出力から結果を決める。 exitCode が 0 で、 result が成功のときだけ ok。 */
export function claudeJsonOutcome(stdout: string, exitCode: number | null): ClaudeJsonOutcome {
  const event = parseClaudeResultEvent(stdout);
  if (!event) return { ok: exitCode === 0, stdout, errorText: "", event: null };
  const text = typeof event.result === "string" ? event.result : "";
  const success = event.subtype === "success" && event.is_error !== true;
  if (exitCode === 0 && success) return { ok: true, stdout: text, errorText: "", event };
  const errors = Array.isArray(event.errors) ? event.errors.filter((e): e is string => typeof e === "string") : [];
  const reason = [event.subtype && event.subtype !== "success" ? String(event.subtype) : "", text, ...errors].filter(Boolean).join("\n");
  return { ok: false, stdout: "", errorText: reason, event };
}
