/**
 * 保存期間の掃除を組み立てる (composition)。 env から期間を解決し、 DB の repo とファイル削除を
 * use case (retention-sweep) の手順へ結び、 走らせるかの判定 (sweep-schedule) と結果のログ、
 * 成功時刻の記録、 WAL の切り詰めを受け持つ。
 *
 * 期間の env が不正なら組み立ての時点で投げる (起動時に気付ける。黙って既定に戻さない)。
 *
 * DB は非同期の口 (spec/design/db-port.md) 越しに触る。 まだ同期で書かれた repo (組織キー予算) は、 移行の
 * 間の橋渡し (`legacySqliteDatabase`) で同じ接続を受け取る。 その repo を口へ移すタスクで、 この橋渡しを消す。
 */

import { CostOneShotCallsRepo } from "../db/cost-one-shot-calls-repo.js";
import { legacySqliteDatabase } from "../db/port/sqlite-driver.js";
import type { DbPort } from "../db/port/types.js";
import { RetentionExpiryRepo } from "../db/retention-expiry-repo.js";
import { RetentionStateRepo } from "../db/retention-state-repo.js";
import { pruneExpiredArchiveFiles } from "./file-pruner.js";
import { orgBudgetRetentionSteps } from "./org-budget-retention-steps.js";
import { resolveRetentionPolicy, type RetentionPolicy } from "./policy.js";
import { runRetentionSweep, type RetentionDbStep, type RetentionFileStep, type RetentionSweepResult } from "./retention-sweep.js";
import type { OpenedSideStoreSweep, SideStoreSweepSource } from "./side-store-retention.js";
import { shouldRunRetentionSweep } from "./sweep-schedule.js";

export interface RetentionRuntimeLog {
  info(obj: Record<string, unknown>, message: string): void;
  warn(obj: Record<string, unknown>, message: string): void;
}

export interface RetentionRuntimeDeps {
  readonly db: DbPort;
  readonly env: Readonly<Record<string, string | undefined>>;
  readonly logArchiveDir: string | null;
  readonly channelArchiveDir: string | null;
  /** 委託の初回指示ファイルの置き場 (src/delegation/service.ts の promptsDir)。 */
  readonly delegationPromptsDir: string | null;
  /**
   * ログ行 (transcript_logs / session_messages) を zip へ退避するまでの日数。 zip の中身は退避の時点で
   * 既にこの日数だけ古いので、 zip はその分だけ早く消す (中身の最古が logArchiveDays を超えないように)。
   */
  readonly logRowRetentionDays: number;
  readonly log: RetentionRuntimeLog;
  readonly nowMs?: () => number;
  /**
   * 本体の DB とは別の保管庫 (観測・AWS・Colab・GLab-UnityHub。 spec/data/log-retention.md §8)。 周期ごとに開き、
   * 手順の後に WAL を切り詰めて閉じる。 ファイルが無いものは開かない。
   */
  readonly sideStores?: readonly SideStoreSweepSource[];
}

export interface RetentionRuntime {
  readonly policy: RetentionPolicy;
  /** 判定 (sweep-schedule) を通ったときだけ走らせる。 走らせなければ null。 sweeper の毎周期から呼ぶ。 */
  readonly tick: (input: { inNightWindow: boolean }) => Promise<RetentionSweepResult | null>;
  /** 判定を通さずに走らせる。 */
  readonly run: () => Promise<RetentionSweepResult>;
}

export { ORG_BUDGET_ADMIN_LOG_DAYS, ORG_BUDGET_PERSON_MARK_DAYS } from "./org-budget-retention-steps.js";

function dbSteps(db: DbPort, nowMs: () => number): RetentionDbStep[] {
  const expiry = new RetentionExpiryRepo(db);
  const oneShots = new CostOneShotCallsRepo(db);
  const body = (policy: RetentionPolicy) => policy.humanMessageBodyDays;
  const metadata = (policy: RetentionPolicy) => policy.personalMetadataDays;
  return [
    { name: "chat-bodies", days: body, run: (cutoff, limit) => expiry.redactChatBodies(cutoff, limit, nowMs()) },
    { name: "conversation-bodies", days: body, run: (cutoff, limit) => expiry.redactConversationBodies(cutoff, limit) },
    { name: "delivered-conversation-bodies", days: (p) => p.deliveredInputBodyDays, run: (cutoff, limit) => expiry.redactDeliveredConversationBodies(cutoff, limit) },
    { name: "delegation-prompts", days: body, run: (cutoff, limit) => expiry.clearDelegationPrompts(cutoff, limit) },
    { name: "subsidiary-requests", days: body, run: (cutoff, limit) => expiry.clearSubsidiaryRequests(cutoff, limit) },
    { name: "private-consultation-intakes", days: body, run: (cutoff, limit) => expiry.clearClosedConsultationIntakes(cutoff, limit) },
    { name: "knowledge-search-requests", days: body, run: (cutoff, limit) => expiry.clearKnowledgeSearchRequests(cutoff, limit) },
    { name: "chat-reactions", days: body, run: (cutoff, limit) => expiry.deleteReactions(cutoff, limit) },
    { name: "discord-message-map", days: body, run: (cutoff, limit) => expiry.deleteDiscordMessageMap(cutoff, limit) },
    { name: "federation-outbox", days: body, run: (cutoff, limit) => expiry.deleteFederationOutbox(cutoff, limit) },
    { name: "one-shot-prompts", days: (p) => p.oneShotPromptDays, run: (cutoff, limit) => oneShots.clearPromptsOlderThan(cutoff, limit, nowMs()) },
    { name: "one-shot-calls", days: (p) => p.oneShotAuditDays, run: (cutoff, limit) => oneShots.purgeOlderThan(cutoff, limit) },
    { name: "chat-ids", days: metadata, run: (cutoff, limit) => expiry.stripChatIds(cutoff, limit) },
    { name: "conversation-authors", days: metadata, run: (cutoff, limit) => expiry.stripConversationAuthors(cutoff, limit) },
    { name: "consult-api-requester-ids", days: metadata, run: (cutoff, limit) => expiry.stripConsultApiRequesterIds(cutoff, limit) },
    { name: "erasure-log", days: metadata, run: (cutoff, limit) => expiry.deleteErasureLog(cutoff, limit) },
    // 組織キー予算の表と止めた依頼者の印 (spec/feature/org-key-budget.md §10.3)。
    // 移行の間の橋渡し (組織キー予算の repo を口へ移すまで)。
    ...orgBudgetRetentionSteps(legacySqliteDatabase(db)),
  ];
}

function fileSteps(deps: RetentionRuntimeDeps): RetentionFileStep[] {
  return [
    {
      name: "log-archive", dir: deps.logArchiveDir, kind: "log-archive",
      days: (p) => Math.max(0, p.logArchiveDays - deps.logRowRetentionDays),
    },
    { name: "channel-archive", dir: deps.channelArchiveDir, kind: "channel-archive", days: (p) => p.channelArchiveDays },
    { name: "delegation-prompt-files", dir: deps.delegationPromptsDir, kind: "delegation-prompt", days: (p) => p.humanMessageBodyDays },
  ];
}

export function createRetentionRuntime(deps: RetentionRuntimeDeps): RetentionRuntime {
  const policy = resolveRetentionPolicy(deps.env);
  const nowMs = deps.nowMs ?? (() => Date.now());
  const state = new RetentionStateRepo(deps.db);
  const steps = dbSteps(deps.db, nowMs);
  const files = fileSteps(deps);
  let lastAttemptMs: number | null = null;

  const run = async (): Promise<RetentionSweepResult> => {
    lastAttemptMs = nowMs();
    const opened: OpenedSideStoreSweep[] = [];
    const sideErrors: Array<{ step: string; message: string }> = [];
    for (const source of deps.sideStores ?? []) {
      try {
        const sweep = await source.open();
        if (sweep) opened.push(sweep);
      } catch (error) {
        sideErrors.push({ step: `${source.name}-open`, message: (error as Error).message });
      }
    }
    const swept = await runRetentionSweep({
      policy,
      nowMs,
      pruneArchiveFiles: (input) => pruneExpiredArchiveFiles(input),
      fileSteps: files,
      dbSteps: [...steps, ...opened.flatMap((sweep) => sweep.steps)],
    });
    // 別の保管庫も、 消した行の旧いページが WAL に残らないよう切り詰めてから閉じる。
    for (const sweep of opened) {
      try {
        await sweep.finish();
      } catch (error) {
        deps.log.warn({ store: sweep.name, err: (error as Error).message }, "side store wal checkpoint after retention sweep failed");
      }
    }
    const result: RetentionSweepResult = { ...swept, errors: [...swept.errors, ...sideErrors] };
    if (result.errors.length === 0) await state.recordSuccess(nowMs());
    // 消した行の旧いページが WAL に残らないよう、 掃除のあとに WAL を切り詰める (spec §6.2)。
    // 読み手が居て切り詰めきれなくても失敗にはしない (次の夜にまた試す)。 Postgres の版の後始末
    // (VACUUM など) は移行の C-8 で足す。
    try {
      if (deps.db.kind === "sqlite") await deps.db.query("PRAGMA wal_checkpoint(TRUNCATE)");
    } catch (error) {
      deps.log.warn({ err: (error as Error).message }, "wal checkpoint after retention sweep failed");
    }
    logResult(deps.log, result);
    return result;
  };

  const tick = async (input: { inNightWindow: boolean }): Promise<RetentionSweepResult | null> => {
    const due = shouldRunRetentionSweep({
      nowMs: nowMs(), inNightWindow: input.inNightWindow, lastSuccessMs: await state.lastSuccessMs(), lastAttemptMs,
    });
    return due ? run() : null;
  };

  return { policy, tick, run };
}

/** 件数と真偽だけを出す。 本文・ファイル名 (チャンネル名を含む)・ID は出さない。 */
function logResult(log: RetentionRuntimeLog, result: RetentionSweepResult): void {
  const summary = {
    files: Object.fromEntries(Object.entries(result.files).map(([name, r]) => [name, { deleted: r.deleted, failed: r.failed }])),
    rows: Object.fromEntries(Object.entries(result.rows).filter(([, r]) => r.changed > 0).map(([name, r]) => [name, r.changed])),
    truncated: Object.entries(result.rows).filter(([, r]) => r.truncated).map(([name]) => name),
    failed_steps: result.errors.map((error) => error.step),
  };
  if (result.errors.length > 0) log.warn({ ...summary, errors: result.errors }, "retention sweep finished with errors");
  else log.info(summary, "retention sweep finished");
}
