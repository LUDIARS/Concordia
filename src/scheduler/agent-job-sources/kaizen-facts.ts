import type { DbQueryable } from "../../db/port/types.js";
import { queryOne } from "../../db/port/db-port.js";
import { dialectOf } from "../../db/port/dialect.js";
import type { KaizenDay, KaizenFacts } from "../agent-jobs/kaizen-daily.js";
import type { CronJobDefinition } from "../cron-jobs.js";

/** Aggregate on the Cc connection. No source rows or free text leave this adapter. */
export function createKaizenFactsReader(db: DbQueryable, jobs: readonly CronJobDefinition[]) {
  const args = {
    callNames: JSON.stringify([...new Set(jobs.map((job) => job.call_name))]),
    jobNames: JSON.stringify(jobs.map((job) => job.name)),
  };
  const d = dialectOf(db);
  const failedRunsSql = `
    SELECT CASE WHEN call_name IN (${d.jsonEachText()}) THEN call_name ELSE 'other' END AS call_name,
      CASE WHEN status = 'spawn_failed' THEN 'spawn_failed'
           WHEN error IS NULL OR trim(error) = '' THEN 'unspecified'
           WHEN lower(error) LIKE '%timeout%' OR lower(error) LIKE '%timed out%' THEN 'timeout'
           WHEN lower(error) LIKE '%rate_limit%' OR lower(error) LIKE '%rate limit%' THEN 'rate_limit'
           WHEN lower(error) LIKE '%unauthorized%' OR lower(error) LIKE '%authentication%' THEN 'auth'
           ELSE 'failed' END AS reason,
      count(*) AS count
    FROM delegation_runs
    WHERE status IN ('failed', 'spawn_failed') AND finished_at >= ? AND finished_at < ?
    GROUP BY 1, 2 ORDER BY count DESC, call_name, reason
  `;
  const failedJobsSql = `
    WITH failures(job) AS (
      SELECT substr(triggered_by, 6, ${d.position("substr(triggered_by, 6) || ':'", "':'")} - 1)
      FROM delegation_runs
      WHERE status IN ('failed', 'spawn_failed') AND finished_at >= ? AND finished_at < ?
        AND substr(triggered_by, 1, 5) = 'cron:'
      UNION ALL
      SELECT ${d.jsonText("params", "$.job")}
      FROM agent_instructions
      WHERE status = 'failed' AND finished_at >= ? AND finished_at < ?
        AND ${d.jsonValid("params")} AND substr(${d.jsonText("params", "$.dedupe_key")}, 1, 5) = 'cron:'
    )
    SELECT job, count(*) AS count FROM failures
    WHERE job IN (${d.jsonEachText()})
    GROUP BY job ORDER BY count DESC, job
  `;
  const waitingSql = `
    SELECT count(*) AS count FROM control_cards
    WHERE raised_at < ? AND (closed_at IS NULL OR closed_at >= ?)
      AND (discarded_at IS NULL OR discarded_at >= ?)
  `;
  const deniedSql = `
    SELECT kind, count(*) AS count FROM session_events
    WHERE ts >= ? AND ts < ?
      AND (kind = 'harness.task_branch.repeated_denial'
        OR (kind = 'push_hook_decision' AND ${d.jsonValid("payload")} AND ${d.jsonBoolean("payload", "$.allowed")} = 0))
    GROUP BY kind ORDER BY count DESC, kind
  `;
  const requeuesSql = `
    SELECT CASE WHEN applied_at <= ?
      THEN COALESCE((SELECT count FROM agent_instruction_requeue_counts WHERE jst_date = ?), 0) END AS count
    FROM schema_migrations WHERE name = 'cron-agent-job-evidence'
  `;
  return async ({ date, start, end }: KaizenDay): Promise<KaizenFacts> => {
    const range = { start: start.getTime(), end: end.getTime() };
    return {
      failed_runs: await db.query<KaizenFacts["failed_runs"][number]>(failedRunsSql, [args.callNames, range.start, range.end]),
      failed_cron_jobs: await db.query<KaizenFacts["failed_cron_jobs"][number]>(failedJobsSql, [
        range.start, range.end, start.toISOString(), end.toISOString(), args.jobNames,
      ]),
      human_waiting: (await queryOne<{ count: number }>(db, waitingSql, [range.end, range.end, range.end]))?.count ?? 0,
      instruction_requeues: (await queryOne<{ count: number | null }>(db, requeuesSql, [range.start, date]))?.count ?? null,
      hook_denials: await db.query<KaizenFacts["hook_denials"][number]>(deniedSql, [range.start / 1000, range.end / 1000]),
    };
  };
}
