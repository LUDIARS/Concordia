/**
 * `claude -p --output-format json` (と stream-json の result の行) の usage を、 精算に使う形にする (純関数)。
 *
 * - 正本は応答の usage と単価表 (CLI が出す `total_cost_usd`・`costUSD` は使わない。 単価の正本は price-table.ts)。
 * - `modelUsage` (モデルごとの累計) を足し合わせる。 キャッシュ書き込みは 5 分・1 時間の内訳があればそれを使い、
 *   無ければ全部を 1 時間 (高い方) として数える。 Web 取得の回数は全体の `usage.server_tool_use` から読む。
 * - 複数のモデルを使ったときは、 足した usage を一番高いモデル (単価の無いモデルがあればそれ) で精算する
 *   (分からない費用を少なく見積もらない。 単価の無いモデルなら見積もり額のまま `estimated` になる)。
 * - 値が壊れている・`modelUsage` が無いときは null (見積もり額のまま `estimated` で確定する)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 4・5
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT) §10.3
 */
import { orgKeyPrice } from "../cost/price-table.js";
import { emptyOrgKeyCallUsage, type OrgKeyCallUsage } from "./budget-settlement.js";

export interface OneShotSettlementUsage {
  /** 精算に使うモデル。 */
  model: string;
  usage: OrgKeyCallUsage;
}

function record(value: unknown): Record<string, unknown> | null {
  return typeof value === "object" && value !== null && !Array.isArray(value) ? value as Record<string, unknown> : null;
}

/** 0 以上の整数か。 項目が無ければ 0。 壊れていれば null。 */
function count(value: unknown): number | null {
  if (value === undefined || value === null) return 0;
  return typeof value === "number" && Number.isInteger(value) && value >= 0 ? value : null;
}

function modelUsage(entry: Record<string, unknown>): OrgKeyCallUsage | null {
  const input = count(entry.inputTokens);
  const output = count(entry.outputTokens);
  const cacheRead = count(entry.cacheReadInputTokens);
  const cacheWrite = count(entry.cacheCreationInputTokens);
  const write5m = count(entry.cacheCreationEphemeral5mInputTokens);
  const write1h = count(entry.cacheCreationEphemeral1hInputTokens);
  const search = count(entry.webSearchRequests);
  if ([input, output, cacheRead, cacheWrite, write5m, write1h, search].some((value) => value === null)) return null;
  const hasSplit = entry.cacheCreationEphemeral5mInputTokens !== undefined || entry.cacheCreationEphemeral1hInputTokens !== undefined;
  // 内訳が合計に足りないときは、 足りない分を 1 時間として数える。
  const splitTotal = write5m! + write1h!;
  return {
    inputTokens: input!,
    outputTokens: output!,
    cacheReadTokens: cacheRead!,
    cacheWrite5mTokens: hasSplit ? write5m! : 0,
    cacheWrite1hTokens: hasSplit ? write1h! + Math.max(0, cacheWrite! - splitTotal) : cacheWrite!,
    webSearchRequests: search!,
    webFetchRequests: 0,
  };
}

function add(a: OrgKeyCallUsage, b: OrgKeyCallUsage): OrgKeyCallUsage {
  return {
    inputTokens: a.inputTokens + b.inputTokens,
    cacheReadTokens: a.cacheReadTokens + b.cacheReadTokens,
    cacheWrite5mTokens: a.cacheWrite5mTokens + b.cacheWrite5mTokens,
    cacheWrite1hTokens: a.cacheWrite1hTokens + b.cacheWrite1hTokens,
    outputTokens: a.outputTokens + b.outputTokens,
    webSearchRequests: a.webSearchRequests + b.webSearchRequests,
    webFetchRequests: a.webFetchRequests + b.webFetchRequests,
  };
}

/** 精算に使うモデル: 単価の無いモデルがあればそれ、 無ければ出力の単価 (同じなら入力の単価) が一番高いモデル。 */
function costliestModel(models: readonly string[]): string {
  const unpriced = models.find((model) => orgKeyPrice("anthropic", model) === null);
  if (unpriced) return unpriced;
  return [...models].sort((a, b) => {
    const pa = orgKeyPrice("anthropic", a)!;
    const pb = orgKeyPrice("anthropic", b)!;
    return pb.outputPerMtok - pa.outputPerMtok || pb.inputPerMtok - pa.inputPerMtok || a.localeCompare(b);
  })[0]!;
}

/**
 * CLI の result の出来事から精算に使う usage を取り出す。 取り出せなければ null。
 * 呼び出しが 1 回も無かった (API を呼ぶ前に終わった) ときは、 0 の usage と頼んだモデルを返す。
 */
export function claudeOneShotUsage(event: unknown, requestedModel: string): OneShotSettlementUsage | null {
  const result = record(event);
  if (!result || result.type !== "result") return null;
  const models = record(result.modelUsage);
  if (!models) return null;
  const names = Object.keys(models);
  if (names.length === 0) return { model: requestedModel, usage: emptyOrgKeyCallUsage() };
  let total = emptyOrgKeyCallUsage();
  for (const name of names) {
    const entry = record(models[name]);
    if (!entry) return null;
    const usage = modelUsage(entry);
    if (!usage) return null;
    total = add(total, usage);
  }
  const serverTools = record(record(result.usage)?.server_tool_use);
  const fetches = count(serverTools?.web_fetch_requests);
  if (fetches === null) return null;
  total.webFetchRequests = fetches;
  return { model: costliestModel(names), usage: total };
}
