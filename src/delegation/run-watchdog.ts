/**
 * @implements spec/tasks/2026-08-08-delegation-run-watchdog.md
 *
 * 委託 run watchdog — 委託先の進捗を機械的に確認する。
 *
 * 「委託して放置」の対策 (2026-08-08 neco 指示)。 LLM は判断に関与しない:
 *   - active な delegation run (launching/spawned/running) を周期走査する。
 *   - 子セッションの transcript_logs の最終 ts を活動時刻とする (last_seen_at は
 *     WS ハートビート = プロセス生存でしかないため使わない — stalled-session-nudge と同方針)。
 *   - idleSec (既定 1800) 以上活動が無く、 ask で人間判断待ちでもなければ、 子へ
 *     「状況を報告せよ」を inject する (= 委託先への確認)。
 *   - 子が死んでいる / 切断している / 確認 maxNudges 回に無応答なら、 親セッションへ
 *     1 回だけエスカレーション通知する。
 *
 * 永続化: 点検・確認・エスカレーションの状態はすべて delegation_runs の watchdog_*
 * 列に持つ (in-memory Map は使わない)。 Cc を再起動しても監視と抑止は外れない。
 *
 * run の status はここでは一切書き換えない (queue.ts:19-22 の「疑わしきは status を
 * 触らない」方針を踏襲。 スロット解放は queue の stale 判定の責務)。
 *
 * spec/tasks/2026-08-08-delegation-run-watchdog.md。
 */

import type { DelegationRunRow } from "../db/delegation-repo.js";
import type { SessionRow } from "../shared/types.js";
import { buildStatusReportGuidance } from "./status-report-policy.js";
import { buildProgressReportGuidance } from "../control/periodic-progress-guidance.js";
import { isAwaitingHumanInput, readSessionTranscriptTail, shouldNudge } from "../control/stalled-session-nudge.js";
import { eventBus } from "../events.js";
import { createChildLogger } from "../shared/logger.js";
import { startSupervisedInterval, type SupervisedIntervalHandle } from "../shared/loop-bulkhead.js";
import {
  buildUnstartedInjectText,
  DEFAULT_UNSTARTED_SEC,
  shouldReinjectUnstarted,
  UNSTARTED_SCAN_INTERVAL_MS,
} from "./unstarted-run.js";
import type { Awaitable } from "../shared/awaitable.js";

const log = createChildLogger("delegation-watchdog");

export const DELEGATION_WATCHDOG_SOURCE = "auto:delegation-watchdog";

export interface RunWatchdogRunsRepo {
  listActiveRuns(): Promise<DelegationRunRow[]>;
  recordWatchdogCheck(id: string, nowMs: number): Promise<void>;
  recordWatchdogNudge(id: string, nowMs: number, lastActivityMs: number): Promise<void>;
  recordWatchdogEscalation(id: string, nowMs: number): Promise<boolean>;
  /** 親の無い run の終端記録に使う (DelegationRepo.updateRunStatus)。 */
  updateRunStatus?(id: string, status: "failed", error: string): Promise<unknown>;
}

/** 親の無い run で子が status 報告なしに終わったときの終端理由。 */
export const ORPHAN_CHILD_ENDED_ERROR = "child_ended_without_status_report";

export interface RunWatchdogSessionsRepo {
  findSession(id: string): Awaitable<SessionRow | null>;
  appendEvent(event: { session_id: string; ts: number; kind: string; payload: unknown }): void | Promise<void>;
}

export interface DelegationRunWatchdogOptions {
  /** Share a contact slot with periodic progress / stall nudge; false consumes no watchdog attempt. */
  claimChildContact?: (child: SessionRow, activityMs: number, nowMs: number) => Awaitable<boolean>;
  runs: RunWatchdogRunsRepo;
  sessions: RunWatchdogSessionsRepo;
  /** 子セッションの最終活動時刻 (epoch-秒)。 transcript_logs の MAX(ts)。 null = 計測不能。 */
  lastActivitySec(sessionId: string): Awaitable<number | null>;
  /** 有効/無効・閾値は毎 tick live 評価する (WebUI 設定が再起動なしで効く)。 */
  resolveEnabled(): boolean;
  resolveIdleSec(): number;
  resolveMaxNudges(): number;
  /**
   * 未着手 (transcript 0 行) とみなすまでの秒数。 省略時は既定 300 秒。
   * idle 判定とは別軸なので閾値も別に持つ (未着手は分単位で拾いたい)。
   */
  resolveUnstartedSec?(): number;
  /** scan 周期 (ms)。 既定 30 分。 */
  intervalMs?: number;
  now?: () => number;
  /** ask 判定用の transcript 末尾読み (テスト用 seam)。 */
  readTranscriptTail?: (s: SessionRow) => Promise<string | null>;
}

export interface DelegationRunWatchdogHandle {
  stop: () => void;
  /** 1 周分の走査を即実行 (テスト・手動用)。 実施した操作の一覧を返す。 */
  runOnce: () => Promise<Array<{ runId: string; action: "nudged" | "escalated" }>>;
}

/** 子への確認 inject の本文。 委託先はこの run の子セッション (AI)。 */
export function buildChildNudgeText(run: DelegationRunRow, idleMinutes: number): string {
  return [
    `[delegation:${run.id}] [自動確認] 最後の活動から ${idleMinutes} 分以上経過しました。進捗の報告を確認してください。`,
    "",
    buildProgressReportGuidance(),
    "- この確認は status の送信を求めていません。",
    ...(run.prompt_file_path ? [`- 依頼内容が手元に無ければ、 先に委託本文 \`${run.prompt_file_path}\` を読んでください。`] : []),
    "- 作業が続くなら継続してください。",
    ...buildStatusReportGuidance(`/v1/delegation/runs/${run.id}/status`),
    "- 詰まっている場合は原因を 1 行で報告し、人間の判断が必要なら ask マーカーで質問してください。",
  ].join("\n");
}

/** 親へのエスカレーション本文。 理由は機械判定の事実だけを書く。 */
export function buildEscalationText(
  run: DelegationRunRow,
  reason: "child_missing" | "child_not_active" | "child_disconnected" | "unresponsive" | "never_started",
  nudgeCount: number,
): string {
  const reasonText = {
    child_missing: "子セッションが見つかりません",
    child_not_active: "子セッションが終了しています (status 報告なし)",
    child_disconnected: "子セッションの接続が切れており、確認を届けられません",
    unresponsive: `${nudgeCount} 回の自動確認に応答がありません`,
    never_started: `委託プロンプトが届かないまま ${nudgeCount} 回の再送に応答がありません`,
  }[reason];
  return [
    `[delegation:${run.id}] [watchdog] 委託先が停滞しています: ${reasonText}。`,
    `child: ${run.child_session_id ?? "(未紐付け)"} / call: ${run.call_name}`,
    "run の状況を確認し、再委託・失敗処理・引き取りのいずれかを判断してください。",
  ].join("\n");
}

export function startDelegationRunWatchdog(
  opts: DelegationRunWatchdogOptions,
): DelegationRunWatchdogHandle {
  // 未着手検知は分単位で拾いたいので、 走査自体は idle 判定の周期より短く回す。
  // 走査は active run の DB 読みだけで安く、 再送の間隔は各判定側の cooldown が抑える。
  const intervalMs = Math.min(opts.intervalMs ?? 30 * 60 * 1000, UNSTARTED_SCAN_INTERVAL_MS);
  const now = opts.now ?? Date.now;
  const readTail = opts.readTranscriptTail ?? readSessionTranscriptTail;
  let supervised: SupervisedIntervalHandle | null = null;

  async function escalate(
    run: DelegationRunRow,
    reason: Parameters<typeof buildEscalationText>[1],
    nowMs: number,
  ): Promise<boolean> {
    // DB 側の条件付き UPDATE が 1 回きりを保証する (再起動をまたいでも二重通知しない)。
    if (!(await opts.runs.recordWatchdogEscalation(run.id, nowMs))) return false;
    const nowSec = Math.floor(nowMs / 1000);
    const text = buildEscalationText(run, reason, run.watchdog_nudge_count ?? 0);
    if (run.parent_session_id) {
      // 親が生きていれば status 通知 (api/delegation.ts) と同じ 3 点セットで届ける。
      await opts.sessions.appendEvent({
        session_id: run.parent_session_id,
        ts: nowSec,
        kind: "inject",
        payload: { text, source: `delegation:${run.id}:watchdog` },
      });
      eventBus.emit({
        type: "session.inject",
        target_session_id: run.parent_session_id,
        text,
        source: `delegation:${run.id}:watchdog`,
        ts: nowSec,
      });
      eventBus.emit({
        type: "delegation.mirror",
        target_session_id: run.parent_session_id,
        run_id: run.id,
        child_session_id: run.child_session_id,
        text,
        ts: nowSec,
      });
    }
    log.warn(
      { run_id: run.id, child_session_id: run.child_session_id, reason, parent_session_id: run.parent_session_id },
      "delegation run escalated to parent",
    );
    return true;
  }

  /** 子セッションへの自動確認を届ける (イベント永続化 + 配信は 1 箇所に閉じる)。 */
  async function deliverNudge(childSessionId: string, text: string, nowMs: number): Promise<void> {
    const ts = Math.floor(nowMs / 1000);
    await opts.sessions.appendEvent({
      session_id: childSessionId,
      ts,
      kind: "inject",
      payload: { text, source: DELEGATION_WATCHDOG_SOURCE },
    });
    eventBus.emit({
      type: "session.inject",
      target_session_id: childSessionId,
      text,
      source: DELEGATION_WATCHDOG_SOURCE,
      ts,
    });
  }

  async function runOnce(): Promise<Array<{ runId: string; action: "nudged" | "escalated" }>> {
    if (!opts.resolveEnabled()) return [];
    const nowMs = now();
    const idleThresholdMs = Math.max(1, opts.resolveIdleSec()) * 1000;
    const unstartedThresholdMs = Math.max(1, opts.resolveUnstartedSec?.() ?? DEFAULT_UNSTARTED_SEC) * 1000;
    const maxNudges = Math.max(1, opts.resolveMaxNudges());
    const actions: Array<{ runId: string; action: "nudged" | "escalated" }> = [];

    for (const run of await opts.runs.listActiveRuns()) {
      // 子が未紐付けの run は spawn 待ちか spawn 失敗。 6h の stale 判定は queue の責務。
      if (!run.child_session_id) continue;
      await opts.runs.recordWatchdogCheck(run.id, nowMs);

      const child = await opts.sessions.findSession(run.child_session_id);
      if (!child) {
        if (await escalate(run, "child_missing", nowMs)) actions.push({ runId: run.id, action: "escalated" });
        continue;
      }
      if (child.status !== "active") {
        // completed/failed の status 報告なしに子だけが終了した = 放置された委託。
        if (await escalate(run, "child_not_active", nowMs)) {
          actions.push({ runId: run.id, action: "escalated" });
          // 親が無ければ通知は誰にも届かず、run は running のまま残り続ける。
          // 引き取り手がいないので、ここで失敗として閉じる (子は既に終わっており再開しない)。
          if (!run.parent_session_id) await opts.runs.updateRunStatus?.(run.id, "failed", ORPHAN_CHILD_ENDED_ERROR);
        }
        continue;
      }

      const lastSec = await opts.lastActivitySec(run.child_session_id);
      if (!await eventBus.canDeliverInject({type:"session.inject",target_session_id:run.child_session_id,
        text:"",source:DELEGATION_WATCHDOG_SOURCE,ts:Math.floor(nowMs/1000)})) continue;
      if (lastSec == null) {
        // transcript が 1 行も無い = ターンが 1 度も回っていない = 委託プロンプトが
        // 届いていない。 活動時刻が測れないので spawn からの経過を基準に拾う
        // (unstarted-run.ts)。 ここを `continue` にしていた間、 一番助けが要る状態
        // だけが監視から外れていた。
        if (
          !shouldReinjectUnstarted({
            createdAtMs: run.created_at,
            nowMs,
            thresholdMs: unstartedThresholdMs,
            lastNudgeMs: run.watchdog_last_nudge_at ?? null,
          })
        ) {
          continue;
        }
        if ((run.watchdog_nudge_count ?? 0) >= maxNudges) {
          if (await escalate(run, "never_started", nowMs)) actions.push({ runId: run.id, action: "escalated" });
          continue;
        }
        if (child.ws_clients <= 0) {
          // 接続が無ければ再送も届かない。 プロンプト未達のまま放置になるので親へ上げる。
          if (await escalate(run, "child_disconnected", nowMs)) actions.push({ runId: run.id, action: "escalated" });
          continue;
        }
        await opts.runs.recordWatchdogNudge(run.id, nowMs, run.created_at);
        await deliverNudge(run.child_session_id, buildUnstartedInjectText(run), nowMs);
        actions.push({ runId: run.id, action: "nudged" });
        log.warn(
          {
            run_id: run.id,
            child_session_id: run.child_session_id,
            since_spawn_sec: Math.round((nowMs - run.created_at) / 1000),
          },
          "delegation child never started; re-sending the delegation prompt",
        );
        continue;
      }
      const lastActivityMs = lastSec * 1000;
      const idleMs = nowMs - lastActivityMs;
      if (
        !shouldNudge({
          idleMs,
          idleThresholdMs,
          awaiting: false,
          lastNudgeMs: run.watchdog_last_nudge_at ?? null,
          cooldownMs: idleThresholdMs,
          nowMs,
        })
      ) {
        continue;
      }

      const unansweredNudges = run.watchdog_last_nudge_at != null && lastActivityMs > run.watchdog_last_nudge_at
        ? 0
        : (run.watchdog_nudge_count ?? 0);
      if (unansweredNudges >= maxNudges) {
        if (await escalate(run, "unresponsive", nowMs)) actions.push({ runId: run.id, action: "escalated" });
        continue;
      }
      if (child.ws_clients <= 0) {
        // 接続が無いと inject は届かない (silent drop)。 確認できない事実を親へ上げる。
        if (await escalate(run, "child_disconnected", nowMs)) actions.push({ runId: run.id, action: "escalated" });
        continue;
      }
      if (isAwaitingHumanInput(await readTail(child))) {
        log.debug({ run_id: run.id }, "skip nudge: child is awaiting human input (ask)");
        continue;
      }

      if (!await eventBus.canDeliverInject({type:"session.inject",target_session_id:run.child_session_id,
        text:"",source:DELEGATION_WATCHDOG_SOURCE,ts:Math.floor(nowMs/1000)})) continue;
      const latest = await opts.sessions.findSession(child.id);
      if (!latest || latest.status !== "active" || latest.metadata !== child.metadata
        || latest.repo_path !== child.repo_path || latest.repo_origin !== child.repo_origin
        || latest.branch !== child.branch || latest.current_task !== child.current_task) continue;
      if (opts.claimChildContact && !await opts.claimChildContact(latest, lastActivityMs, nowMs)) continue;
      await opts.runs.recordWatchdogNudge(run.id, nowMs, lastActivityMs);
      await deliverNudge(run.child_session_id, buildChildNudgeText(run, Math.round(idleMs / 60_000)), nowMs);
      actions.push({ runId: run.id, action: "nudged" });
      log.info(
        { run_id: run.id, child_session_id: run.child_session_id, idle_sec: Math.round(idleMs / 1000) },
        "delegation child nudged for a status report",
      );
    }
    return actions;
  }

  supervised = startSupervisedInterval("delegation-run-watchdog", runOnce, {
    intervalMs,
    log: { warn: (message) => log.warn(message) },
  });
  log.info({ intervalMs }, "delegation run watchdog started");

  return {
    stop: () => {
      supervised?.stop();
      supervised = null;
    },
    runOnce,
  };
}
