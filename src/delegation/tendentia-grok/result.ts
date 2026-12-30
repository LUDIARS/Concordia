/**
 * Grok の返事 (`--output-format json` の 1 つの JSON) から、保存する JSON を取り出す。
 *
 * 中身の形と採否は Tendentia が検査する。ここでは「JSON のオブジェクト 1 つ」であることだけを確かめる。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

const FENCE_RE = /^```(?:json)?\s*\n([\s\S]*?)\n?```$/i;

export type GrokResult = { ok: true; json: string } | { ok: false; error: string };

function parseObject(value: string): Record<string, unknown> | null {
  try {
    const parsed = JSON.parse(value) as unknown;
    return parsed && typeof parsed === "object" && !Array.isArray(parsed) ? parsed as Record<string, unknown> : null;
  } catch {
    return null;
  }
}

export function readGrokResult(stdout: string): GrokResult {
  const envelope = parseObject(stdout.trim());
  if (!envelope) return { ok: false, error: "grok_output_not_json" };
  if (envelope.type === "error") return { ok: false, error: "grok_reported_error" };
  if (typeof envelope.text !== "string") return { ok: false, error: "grok_output_without_text" };
  const text = envelope.text.trim();
  const body = parseObject(FENCE_RE.exec(text)?.[1] ?? text);
  return body ? { ok: true, json: `${JSON.stringify(body, null, 2)}\n` } : { ok: false, error: "grok_answer_not_json" };
}
