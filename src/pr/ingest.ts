/**
 * PR ingest watcher (取り込み方式 A — stat 派生).
 *
 * `stat.collected` を購読し、 その session の最新 stat payload から open_prs[] を
 * 抽出して pr_records へ UPSERT する. author = 報告した session.
 * エージェント側の追加作業ゼロで「誰がどの PR を open しているか」 が貯まる.
 *
 * 新規 PR を 1 件以上取り込んだら `pr.changed` を emit (Discord / WS 再描画トリガ).
 * 状態遷移 (merged/closed/ci/review) は reconcile.ts (方式 C) が確定する.
 */

import type { SessionsRepo } from "../db/sessions-repo.js";
import type { StatsRepo } from "../db/stats-repo.js";
import type { PrRecordsRepo } from "../db/pr-records-repo.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { parseOpenPrsFromStat, normalizeRepoOrigin } from "./normalize.js";
import { TaskBranchService } from "../harness/reliability/task-branch-service.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("pr-ingest");

export interface PrIngestDeps {
  sessions: SessionsRepo;
  stats: StatsRepo;
  prs: PrRecordsRepo;
}

export interface PrIngestHandle {
  stop: () => void;
  /** テスト用: event を直接食わせる. */
  handle: (ev: ConcordiaEvent) => void | Promise<void>;
}

function safeParse(s: string): unknown {
  try {
    return JSON.parse(s);
  } catch {
    return null;
  }
}

export function startPrIngestWatcher(deps: PrIngestDeps): PrIngestHandle {
  async function handle(ev: ConcordiaEvent): Promise<void> {
    if (ev.type !== "stat.collected") return;
    const session = await deps.sessions.findSession(ev.session_id);
    if (!session) return;
    const latest = await deps.stats.latest(ev.session_id);
    if (!latest) return;
    const prs = parseOpenPrsFromStat(safeParse(latest.payload));
    if (prs.length === 0) return;

    let inserted = 0;
    for (const pr of prs) {
      const existed = await deps.prs.findByKey(pr.repo_origin, pr.number) !== null;
      await deps.prs.upsertFromStat({
        repo_origin: pr.repo_origin,
        number: pr.number,
        title: pr.title,
        url: pr.url,
        head_branch: pr.head_branch,
        repo_path: session.repo_path,
        author_session_id: session.id,
        // 旧 persona 機構の遺構カラム (SQLite 列 drop 回避で残置)。 常に null を書く。
        persona_id: null,
        persona_name: null,
      });
      if (!existed) {
        inserted += 1;
        if (pr.head_branch && pr.head_branch === session.branch && session.repo_origin
          && normalizeRepoOrigin(session.repo_origin) === pr.repo_origin) {
          await new TaskBranchService(deps.sessions).submitted(session.id, {
            repo: session.repo_path, branch: pr.head_branch,
            label: `${pr.repo_origin}#${pr.number} ${pr.title ?? ""}`.trim(),
          }, pr.url || pr.repo_origin + "#" + pr.number);
        }
      }
    }

    if (inserted > 0) {
      log.info(`ingested ${inserted} new PR(s) from session ${ev.session_id.slice(0, 8)}`);
      eventBus.emit({ type: "pr.changed", reason: "ingest", ts: Math.floor(Date.now() / 1000) });
    }
  }

  const unsub = eventBus.subscribe(handle);
  return { stop: () => unsub(), handle };
}
