import { beforeEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ChatRepo } from "../db/chat-repo.js";
import { DelegationRepo } from "../db/delegation-repo.js";
import { DelegationRunSyncReader } from "../db/delegation-run-sync-reader.js";
import { PrRecordsRepo } from "../db/pr-records-repo.js";
import { SessionTaskRecordsRepo } from "../db/session-task-records-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { TasksRepo } from "../db/tasks-repo.js";
import { TranscriptLogsRepo } from "../db/transcript-logs-repo.js";
import { makeChatReadModel } from "./chat-read-models.js";

// 状態カードの単位テストでは外部プローブを切り離し、DB の usage frame 配線だけを検証する。
vi.mock("../anatomia/cache-stats-client.js", () => ({ fetchSessionCacheStats: vi.fn(async () => null) }));
vi.mock("../harness/data-sufficiency.js", () => ({ probeProjectSufficiency: vi.fn(async () => null) }));
// context-estimate は channel-cost-cache 等も別の export を使うので、差し替えは
// ファイル探索を伴う estimateContextTokens だけに留める (全 export 置換だと
// 未定義 export へのアクセスで無関係な経路が壊れる)。
vi.mock("../cost/context-estimate.js", async (importOriginal) => ({
  ...(await importOriginal<typeof import("../cost/context-estimate.js")>()),
  estimateContextTokens: vi.fn(async () => null),
}));

describe("makeChatReadModel.getSessionStatusSnapshot", () => {
  let sessions: SessionsRepo;
  let delegation: DelegationRepo;
  let transcriptLogs: TranscriptLogsRepo;
  let readModel: ReturnType<typeof makeChatReadModel>;

  beforeEach(() => {
    const db = makeTestDb();
    sessions = new SessionsRepo(testDbPort(db));
    delegation = new DelegationRepo(testDbPort(db));
    transcriptLogs = new TranscriptLogsRepo(testDbPort(db));
    readModel = makeChatReadModel({
      chatRepo: new ChatRepo(db),
      sessionsRepo: sessions,
      sessionTaskRecordsRepo: new SessionTaskRecordsRepo(testDbPort(db)),
      tasksRepo: new TasksRepo(db),
      prRecordsRepo: new PrRecordsRepo(db),
      delegationRepo: new DelegationRunSyncReader(db),
    });
  });

  // 2026-12-06 (neco 決定): 状態カード (Discord) に費用を出さない。 費用は WebUI で見る。
  it("状態カードの snapshot に費用 (costBadge) を含めない", async () => {
    await sessions.insertSession({
      id: "codex-sdk-session",
      provider: "codex-sdk",
      repo_path: "E:/Document/Ars/Concordia",
      repo_origin: null,
      branch: "fix/cost",
      host: "test-host",
      started_at: 1,
      last_seen_at: 1,
      transcript_path: null,
      metadata: JSON.stringify({ model: "gpt-5.6-sol" }),
    });
    transcriptLogs.insert({
      session_id: "codex-sdk-session",
      seq: 1,
      ts: 1,
      kind: "raw",
      payload: {
        type: "codex_usage",
        thread_id: "thread-1",
        input_tokens: 100,
        cached_input_tokens: 20,
        output_tokens: 10,
        total_tokens: 110,
      },
    });

    const snapshot = await readModel.getSessionStatusSnapshot("codex-sdk-session", "channel-1");

    expect(snapshot).not.toBeNull();
    expect(snapshot).not.toHaveProperty("costBadge");
  });

  it("runtime model review の metadata は delegation 起動時の設定より優先する", async () => {
    await delegation.createRun({
      id: "run-runtime-review",
      template_id: null,
      call_name: "codex-impl",
      target_provider: "codex",
      args: {},
      rendered_prompt: "implement",
      prompt_file_path: "prompt.md",
      spawn_pid: 1,
      spawn_command: ["codex"],
      triggered_by: "web-spawn",
      status: "running",
      effective_model: "gpt-5.6-sol",
      effort_level: "xhigh",
    });
    await sessions.insertSession({
      id: "runtime-reviewed-session",
      provider: "codex-cli",
      repo_path: "E:/Document/Ars/Concordia",
      repo_origin: null,
      branch: "main",
      host: "test-host",
      started_at: 1,
      last_seen_at: 1,
      transcript_path: null,
      metadata: JSON.stringify({
        delegation_run_id: "run-runtime-review",
        model: "gpt-5.6-terra",
        effort: "medium",
      }),
    });

    expect(await readModel.getSessionRelayState("runtime-reviewed-session")).toMatchObject({
      model: "gpt-5.6-terra",
      effortLevel: "medium",
    });
  });

  it("Castra root ではなく claim 済みの子プロジェクトを状態カードの Repo として表示する", async () => {
    await sessions.insertSession({
      id: "castra-root-session",
      provider: "codex-cli",
      repo_path: "E:/Document/Ars",
      repo_origin: null,
      branch: "codex/concordia-card",
      host: "test-host",
      started_at: 1,
      last_seen_at: 1,
      transcript_path: null,
      metadata: null,
      target_project: "E:/Document/Ars/Concordia",
    });

    expect((await readModel.getSessionRelayState("castra-root-session"))?.repoPath)
      .toBe("E:/Document/Ars/Concordia");
  });
});
