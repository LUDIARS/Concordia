import type { SessionsRepo } from "../db/sessions-repo.js";
import type { CostUsageSampleRow, CostUsageSamplesRepo } from "../db/cost-usage-samples-repo.js";
import type { OrgCostReport, OrgCostRow, OrgCostSubsidiary, OrgCostWindows } from "./org-cost.js";
import type { ChannelCostRow } from "./channel-cost.js";
import { localDateIso } from "./usage-tracker.js";

export interface SampledCostOverview {
  windows: OrgCostWindows;
  channels: ChannelCostRow[];
}

export interface SampledCostOverviewDeps {
  sessions: SessionsRepo;
  samples: CostUsageSamplesRepo;
  subsidiaries: OrgCostSubsidiary[];
  resolveSessionChannelId: (sessionId: string) => Promise<string | null>;
  nowMs?: number;
}

export async function collectSampledCostOverview(deps: SampledCostOverviewDeps): Promise<SampledCostOverview> {
  const nowMs = deps.nowMs ?? Date.now();
  const nowSec = Math.floor(nowMs / 1000);
  const todayStartSec = localMidnightSec(nowMs);
  const weekStartSec = localWeekStartSec(nowMs);
  const rows = await deps.samples.listSince(weekStartSec);
  const active = await deps.sessions.listSessions({ status: "active" });

  return {
    windows: {
      daily: buildReport({
        rows,
        subsidiaries: deps.subsidiaries,
        startSec: todayStartSec,
        endSec: nowSec + 1,
        label: localDateIso(nowMs),
      }),
      weekly: buildReport({
        rows,
        subsidiaries: deps.subsidiaries,
        startSec: weekStartSec,
        endSec: nowSec + 1,
        label: `${localDateIso(weekStartSec * 1000)} - ${localDateIso(nowMs)}`,
      }),
    },
    channels: buildChannelRows(active, rows, await channelIdsOf(active, deps.resolveSessionChannelId)),
  };
}

function localMidnightSec(nowMs: number): number {
  const d = new Date(nowMs);
  return Math.floor(new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime() / 1000);
}

function localWeekStartSec(nowMs: number): number {
  const d = new Date(nowMs);
  return Math.floor(new Date(d.getFullYear(), d.getMonth(), d.getDate() - 6).getTime() / 1000);
}

function buildReport(input: {
  rows: CostUsageSampleRow[];
  subsidiaries: OrgCostSubsidiary[];
  startSec: number;
  endSec: number;
  label: string;
}): OrgCostReport {
  const knownSubs = new Set(input.subsidiaries.map((s) => s.id));
  const bySession = groupBySession(input.rows);
  const bySub = new Map<string, number>();
  let headOffice = 0;
  let total = 0;

  for (const rows of bySession.values()) {
    rows.sort((a, b) => a.ts - b.ts);
    let prevCost: number | null = null;
    for (const r of rows) {
      if (r.ts >= input.endSec) break;
      if (prevCost !== null && r.ts >= input.startSec) {
        const delta = r.cost_tokens - prevCost;
        if (delta > 0) {
          total += delta;
          const sid = r.subsidiary_id;
          if (sid && knownSubs.has(sid)) bySub.set(sid, (bySub.get(sid) ?? 0) + delta);
          else if (!sid) headOffice += delta;
        }
      }
      prevCost = r.cost_tokens;
    }
  }

  return {
    headOffice: { id: null, name: "本社", tokens: headOffice },
    subsidiaries: input.subsidiaries.map((sub) => ({
      id: sub.id,
      name: sub.name,
      tokens: bySub.get(sub.id) ?? 0,
    }) satisfies OrgCostRow),
    totalTokens: total,
    label: input.label,
  };
}

/** セッションごとのチャンネルを先に引く (行の組み立ては同期のまま)。 */
async function channelIdsOf(
  active: Awaited<ReturnType<SessionsRepo["listSessions"]>>,
  resolve: (sessionId: string) => Promise<string | null>,
): Promise<(sessionId: string) => string | null> {
  const ids = new Map<string, string | null>();
  for (const s of active) ids.set(s.id, await resolve(s.id));
  return (sessionId) => ids.get(sessionId) ?? null;
}

function buildChannelRows(
  active: Awaited<ReturnType<SessionsRepo["listSessions"]>>,
  samples: CostUsageSampleRow[],
  channelOf: (sessionId: string) => string | null,
): ChannelCostRow[] {
  const latest = new Map<string, CostUsageSampleRow>();
  for (const s of samples) {
    const prev = latest.get(s.session_id);
    if (!prev || s.ts > prev.ts || (s.ts === prev.ts && s.id > prev.id)) latest.set(s.session_id, s);
  }

  const rows: ChannelCostRow[] = active.map((s) => {
    const sample = latest.get(s.id);
    return {
      sessionId: s.id,
      channelId: channelOf(s.id),
      provider: s.provider,
      contextTokens: sample?.context_tokens ?? null,
      costTokens: sample?.cost_tokens ?? 0,
    };
  });
  rows.sort((a, b) => (b.contextTokens ?? -1) - (a.contextTokens ?? -1) || b.costTokens - a.costTokens);
  return rows;
}

function groupBySession(rows: CostUsageSampleRow[]): Map<string, CostUsageSampleRow[]> {
  const out = new Map<string, CostUsageSampleRow[]>();
  for (const r of rows) {
    const arr = out.get(r.session_id);
    if (arr) arr.push(r);
    else out.set(r.session_id, [r]);
  }
  return out;
}
