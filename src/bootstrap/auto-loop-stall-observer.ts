import type { LoopTask } from "../auto-loop/repository.js";
import type { CutoffObservation, StampedeCutoffPorts } from "../auto-loop/stampede-cutoff.js";
import { observeSessionBlocker } from "../auto-loop/session-blocker-observation.js";
import type { DelegationRepo } from "../db/delegation-repo.js";
import type { DiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { TranscriptLogsRepo } from "../db/transcript-logs-repo.js";
import { readHumanWait } from "../control/human-wait.js";
import { activityFingerprint } from "../control/session-activity.js";
import { observeGitActivity } from "../control/session-activity-observe.js";
import { isSessionEndPending } from "../control/session-end-request-state.js";
import { defaultGitRunner } from "../control/ws-cleanup.js";
import { redactSecrets } from "../shared/redact-secrets.js";
import type { Awaitable } from "../shared/awaitable.js";

export function createAutoLoopStallObserver(deps: {
  runs: Pick<DelegationRepo, "findRun">;
  sessions: Pick<SessionsRepo, "findSession" | "recentEvents">;
  questions: Pick<DiscordPendingQuestionsRepo, "findLatestUnanswered">;
  transcriptLogs: Pick<TranscriptLogsRepo, "listBySession" | "tsSpan">;
  submittedPr(sessionId: string, branch: string): Awaitable<string | null>;
  endSession(sessionId: string): Promise<void>;
}): Pick<StampedeCutoffPorts, "observe" | "stopState" | "stop"> {
  const runFor = async (row: LoopTask) => {
    const run = row.runId ? await deps.runs.findRun(row.runId) : null;
    return run && run.triggered_by === `auto-loop:${row.reference}` && run.child_session_id
      && (!row.stopSessionId || run.child_session_id === row.stopSessionId) ? run : null;
  };
  const stopState: StampedeCutoffPorts["stopState"] = async row => {
    const run = await runFor(row);
    const session = run?.child_session_id && await deps.sessions.findSession(run.child_session_id);
    if (!session || !run) return "unknown";
    if (isSessionEndPending(session.metadata)) return "pending";
    if (session.status === "ended") return "stopped";
    return (session.status === "active" || session.status === "blocked")
      && (run.status === "running" || run.status === "spawned" || run.status === "blocked") ? "active" : "unknown";
  };
  const observe = async (row: LoopTask): Promise<CutoffObservation | null> => {
    const run = await runFor(row);
    const id = run?.child_session_id;
    const session = id && await deps.sessions.findSession(id);
    if (!run || !id || !session) return null;
    const observeBlocker = async () => {
      const current = await deps.sessions.findSession(id);
      if (!current) return null;
      return observeSessionBlocker(await deps.questions.findLatestUnanswered(id), readHumanWait(current.metadata),
        await deps.sessions.recentEvents(id, 50), await deps.transcriptLogs.listBySession(id, { limit: 50, tail: true }));
    };
    const first = await observeBlocker();
    if (!first) return null;
    const worktree = run.spawn_worktree_path ?? run.spawn_cwd ?? session.repo_path;
    const git = await observeGitActivity(defaultGitRunner, { repo_path: worktree });
    // Refresh the session and transcript after Git I/O before returning evidence for a stop.
    const blocker = await observeBlocker();
    if (!blocker || blocker.key !== first.key) return null;
    const progressAt = Math.max(session.started_at, (await deps.transcriptLogs.tsSpan(id))?.last_ts ?? 0) * 1000;
    const branch = run.spawn_branch ?? session.branch;
    const pr = branch ? await deps.submittedPr(id, branch) : null;
    const fingerprint = activityFingerprint({
      conversation: blocker.key, ...git, prs: pr ? [pr] : [], delegations: [run.status], sideReportedAt: null,
    });
    const summary = redactSecrets([
      `作業 ${(session.current_task || row.title).replace(/\s+/g, " ").slice(0, 300)}`,
      `ブランチ ${branch ?? "不明"}`, `worktree ${worktree || "不明"}`, `PR ${pr ?? "提出記録なし"}`,
      `未コミット ${git.worktree === null ? "不明" : git.worktree ? "あり" : "なし"}`,
    ].join("\n"));
    return { sessionId: id, blocker, progressAt, fingerprint, summary };
  };
  return {
    observe, stopState,
    async stop(row) {
      const id = (await runFor(row))?.child_session_id;
      if (id && await stopState(row) === "active") await deps.endSession(id);
    },
  };
}
