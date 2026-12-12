// 本人の iPhone ウィジェット (Scripting) に返す値を、本社 PC のサービスから読み取りだけで組み立てる。
// 返すのは週間残量の % ・Actio の本人の作業中/未着手の題名・Memoria の保存済み要約の抜粋だけ。
// spec: spec/feature/cost-observability.md (SPEC-COST-WIDGET-BRIDGE)
import { readFile } from "node:fs/promises";

export const KEYS = ["chatgpt", "claude", "gemini", "grok"];
const OWNER_CLAUDE_VIEW_HEADER = "x-cc-owner-claude-view";

const integerTime = (n) => Number.isSafeInteger(n) && n > 0 && n < 4_102_444_800 ? n : null;
const pct = (v) => Number.isFinite(v) && v >= 0 && v <= 100 ? v : null;
const trim = (value, length) => typeof value === "string"
  ? Array.from(value.replace(/\s+/g, " ").trim()).slice(0, length).join("") : "";

/** 小さいウィジェット (/cc-ai-usage) の形。4 社の週間残量と計測時刻。 */
export function usageSnapshot(payload, now = Math.floor(Date.now() / 1000)) {
  if (!Array.isArray(payload?.providers) || !payload.providers.some((row) => KEYS.includes(row?.key))) {
    throw new Error("invalid_concordia_payload");
  }
  return {
    checkedAt: now,
    providers: KEYS.map((key) => {
      const row = payload.providers.find((item) => item?.key === key);
      return { key, remainWeeklyPct: pct(row?.remainWeeklyPct), sampledAt: integerTime(row?.sampledAt), resetWeeklyAt: integerTime(row?.resetWeeklyAt) };
    }),
  };
}

async function section(load) {
  try { return { status: "ok", items: await load() }; } catch { return { status: "unavailable", items: [] }; }
}

/** 大きいウィジェット (/ludiars-dashboard) の形。 */
export async function dashboard(read) {
  const [ai, actio, memoria] = await Promise.all([
    section(async () => usageSnapshot(await read.limits()).providers.map((r) => ({ key: r.key, remainWeeklyPct: r.remainWeeklyPct }))),
    section(async () => {
      const [wip, open] = await Promise.all([read.tasks("in_progress"), read.tasks("open")]);
      return [...(wip.tasks ?? []), ...(open.tasks ?? [])]
        .filter((r) => r.publicHidden === false && (r.status === "in_progress" || r.status === "open") && typeof r.title === "string" && r.title.trim())
        .slice(0, 4).map((r) => ({ title: trim(r.title, 64), status: r.status }));
    }),
    section(async () => {
      const { digest } = await read.digest();
      if (digest === null) return [];
      if (!digest || typeof digest.content !== "string") throw new Error("invalid_digest");
      const text = digest.content.replace(/\[([^\]]+)\]\(https?:[^)]+\)/g, "$1").replace(/https?:\/\/\S+/g, "")
        .replace(/[#*]/g, "").replace(/^\s*[-•]\s+/gm, "");
      return [{ date: /^\d{4}-\d{2}-\d{2}$/.test(digest.date) ? digest.date : "", text: trim(text, 220) }];
    }),
  ]);
  return { ai, actio, memoria };
}

/**
 * 下流の読み取り。URL は Excubitor が注入する `<CODE>_URL` (CONCORDIA_URL / ACTIO_URL / MEMORIA_SERVER_URL)。
 * Concordia へは本人表示用の鍵 (CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE の中身) を付け、Claude の本人の枠も受け取る。
 * 鍵が無ければ付けない (Claude は未計測のまま、ほかの値は出る)。
 */
export function createReaders(env = process.env, fetchImpl = fetch) {
  const need = (name) => {
    const value = env[name]?.trim();
    if (!value || !/^http:\/\/(127\.0\.0\.1|localhost)(:\d+)?$/.test(value.replace(/\/$/, ""))) {
      throw new Error(`${name} must be a loopback URL (Excubitor injects it from the catalog)`);
    }
    return value.replace(/\/$/, "");
  };
  const concordia = need("CONCORDIA_URL");
  const actio = need("ACTIO_URL");
  const memoria = need("MEMORIA_SERVER_URL");
  const get = async (url, headers = {}) => {
    const response = await fetchImpl(url, { headers, redirect: "error", signal: AbortSignal.timeout(4000) });
    if (!response.ok) throw new Error("upstream_unavailable");
    return response.json();
  };
  const ownerViewHeaders = async () => {
    const path = env.CONCORDIA_OWNER_CLAUDE_VIEW_TOKEN_FILE?.trim();
    if (!path) return {};
    try {
      const token = (await readFile(path, "utf8")).trim();
      return /^[a-f0-9]{64}$/.test(token) ? { [OWNER_CLAUDE_VIEW_HEADER]: token } : {};
    } catch { return {}; } // 鍵が読めなければ Claude だけ未計測にする (ほかの値は返す)
  };
  return {
    limits: async () => get(`${concordia}/v1/cost/limits/latest`, await ownerViewHeaders()),
    tasks: (status) => get(`${actio}/api/tasks?scope=owned&limit=8&status=${encodeURIComponent(status)}`),
    digest: () => get(`${memoria}/api/rss/digest`),
  };
}
