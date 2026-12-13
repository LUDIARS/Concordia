/**
 * dots へのアクティブなセッションの定期報告の登録 (ユースケース)。
 * 間隔が来たら、受け取られていない前回の報告を閉じてから最新の 1 件を notify_only で積む。
 * 状態 (最後の指令・時刻) は設定ストアに 1 行で持つ。報告の中身の判断は dots-session-report.ts。
 *
 * @implements spec/feature/control-session.md §14 dots への定期報告 (CC-CTL-INV-11 / CC-CTL-INV-12)
 */
import type { InstructionRecord, RegisterInput } from "../agent-instructions/instruction-service.js";
import { startSupervisedInterval, type SupervisedIntervalHandle } from "../shared/loop-bulkhead.js";
import {
  DOTS_REPORT_BODY,
  DOTS_REPORT_DEDUPE_PREFIX,
  DOTS_REPORT_STATE_KEY,
  buildDotsReportParams,
  decideDotsReport,
  normalizeReportInterval,
  readDotsReportState,
  renderDotsReportTitle,
} from "./dots-session-report.js";
import type { SessionWithProgress } from "./session-progress-view.js";

/** 巡回の間隔。報告そのものの間隔は設定 (既定 60 分) で決まる。 */
export const DOTS_REPORT_TICK_MS = 60_000;

export interface DotsReportDispatchPorts {
  isEnabled: () => boolean;
  intervalMinutes: () => number;
  sessions: () => Promise<SessionWithProgress[]>;
  /** セッション ID → プロバイダ (claude-code など)。 */
  providers: () => Promise<ReadonlyMap<string, string>>;
  state: { get(key: string): string | null; set(key: string, value: string): Promise<void> };
  registerOnce: (input: RegisterInput & { dedupeKey: string }) => Promise<{ kind: "registered" | "duplicate"; id: string }>;
  listUnreceivedBefore: (prefix: string, cutoff: Date) => Promise<Pick<InstructionRecord, "id">[]>;
  closeUnreceived: (id: string, summary: string, detail: Record<string, unknown>) => Promise<boolean>;
  now: () => number;
  log: { info(message: string): void; warn(message: string): void };
}

export type DotsReportTickResult =
  | { kind: "skip"; reason: "disabled" | "not_due" | "sessions_unavailable" }
  | { kind: "registered" | "duplicate"; id: string; sessions: number; truncated: number; closed: number };

export function createDotsReportDispatch(ports: DotsReportDispatchPorts) {
  let loop: SupervisedIntervalHandle | null = null;

  async function closeStale(nowMs: number, replacing: string): Promise<number> {
    // 受け取られないまま残った古い報告は、最新が届けば用済み。積む直前に閉じる (CC-CTL-INV-12)。
    const stale = await ports.listUnreceivedBefore(DOTS_REPORT_DEDUPE_PREFIX, new Date(nowMs + 1000));
    let closed = 0;
    for (const record of stale) {
      if (await ports.closeUnreceived(record.id, "新しい定期報告に置き換えたため閉じました", { replaced_by: replacing })) closed += 1;
    }
    return closed;
  }

  async function tick(): Promise<DotsReportTickResult> {
    const nowMs = ports.now();
    const intervalMinutes = normalizeReportInterval(ports.intervalMinutes());
    const state = readDotsReportState(ports.state.get(DOTS_REPORT_STATE_KEY));
    const decision = decideDotsReport({ enabled: ports.isEnabled(), state, nowMs, intervalMinutes });
    if (decision.kind === "skip") return decision;

    let rows: SessionWithProgress[];
    let providers: ReadonlyMap<string, string>;
    try {
      [rows, providers] = await Promise.all([ports.sessions(), ports.providers()]);
    } catch (error) {
      // 状態は進めない。次の巡回で読み直す。
      ports.log.warn(`dots session report: sessions unavailable: ${String(error)}`);
      return { kind: "skip", reason: "sessions_unavailable" };
    }
    const params = buildDotsReportParams({ rows, providers, nowMs, dedupeKey: decision.dedupeKey });
    const closed = await closeStale(nowMs, decision.dedupeKey);
    const registered = await ports.registerOnce({
      agent: "dots",
      type: "notify_only",
      title: renderDotsReportTitle(rows),
      body: DOTS_REPORT_BODY,
      params,
      dedupeKey: decision.dedupeKey,
    });
    await ports.state.set(DOTS_REPORT_STATE_KEY, JSON.stringify({ instruction_id: registered.id, registered_at: nowMs }));
    ports.log.info(`dots session report ${registered.kind} ${registered.id} sessions=${params.observations.length} truncated=${params.truncated} closed=${closed}`);
    return { kind: registered.kind, id: registered.id, sessions: params.observations.length, truncated: params.truncated, closed };
  }

  return {
    tick,
    start(intervalMs = DOTS_REPORT_TICK_MS): void {
      loop?.stop();
      loop = startSupervisedInterval("dots-session-report", async () => { await tick(); }, {
        intervalMs, log: { warn: (message) => ports.log.warn(message) },
      });
    },
    stop(): void {
      loop?.stop();
      loop = null;
    },
  };
}

export type DotsReportDispatch = ReturnType<typeof createDotsReportDispatch>;
