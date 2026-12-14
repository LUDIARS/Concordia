import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../../tests/helpers/db.js";
import { ManagementRepository } from "../../management/repository.js";
import { ManagementService } from "../../management/service.js";
import { SqlGen5JobStore } from "../adapters/job-store.js";
import { ManagementEventWriter, ManagementStageLedger, toGen5ObservedEvent } from "../adapters/management-ledger.js";
import { RegisteredGen5Projects } from "../adapters/project-directory.js";
import { parseGen5ProjectsConfig } from "../domain/project-config.js";
import { Gen5Driver } from "./driver.js";
import { Gen5StageTracker } from "./stage-tracker.js";

const CONFIG = parseGen5ProjectsConfig(JSON.stringify({
  ICE: {
    conflux_project: "ICE", praeforma_project: "p-ice",
    replay: { command: "node", args: ["Tools/autoplay-run.mjs", "--json"], cwd: "D:/MELPOT/ICEUnityProjects" },
  },
}));
const REGISTERED = [
  { code: "ICE", project: "ICE", repo_path: "D:/MELPOT/ICEUnityProjects", repo_origin: "MELPOT/ICEUnityProjects" },
  { code: "Ai", project: "Amicii", repo_path: null, repo_origin: "LUDIARS/Amicii" },
];

function setup() {
  const db = testDbPort(makeTestDb());
  const repo = new ManagementRepository(db);
  let now = 1_000;
  const service = new ManagementService(repo, {
    now: () => (now += 1), id: () => "id", newToken: () => "t", hashToken: (t) => t, inject: () => {},
    liveSessions: async () => [], departmentExists: async () => true,
  });
  const ledger = new ManagementStageLedger(repo);
  const writer = new ManagementEventWriter(service);
  const store = new SqlGen5JobStore(db);
  const projects = new RegisteredGen5Projects({
    list: () => REGISTERED,
    findByRepoOrigin: (origin) => REGISTERED.find((row) => row.repo_origin.toLowerCase() === origin.toLowerCase()) ?? null,
  }, CONFIG);
  const wake = vi.fn();
  const warn = vi.fn();
  const driver = new Gen5Driver({
    projects, writer, jobs: store, wake, warn, now: () => now, tracker: new Gen5StageTracker({ ledger, writer }),
  });
  service.onEventRecorded((event) => driver.onEvent(toGen5ObservedEvent(event)));
  let n = 0;
  const ingest = async (source: string, kind: string, project = "ICE", origin: "ai" | "human" = "ai") => {
    await service.ingestEvent({ event_key: `${source}:${kind}:${(n += 1)}`, source, kind, project_code: project, origin, summary: `${source}:${kind} #${n}` });
    await driver.idle();
  };
  const settle = async () => { for (let i = 0; i < 5; i += 1) await driver.idle(); };
  const cc = async (kind: string) => (await db.query<{ summary: string; origin: string }>(
    "SELECT summary, origin FROM management_events WHERE source = 'cc' AND kind = ? ORDER BY seq", [kind]));
  return { db, service, driver, store, wake, warn, ingest, settle, cc };
}

describe("Gen5Driver (契約 C2・CC-GEN5-DRIVE-02)", () => {
  it("段階の切り替わりを積み、 8 の後の 1 で周回を +1 する (初回の 1 は周回 1)", async () => {
    const t = setup();
    await t.ingest("ig", "playtest-review", "ice"); // 送信元の綴り ice → 登録 ICE
    await t.settle();
    await t.ingest("ig", "feedback-stacked");
    await t.settle();
    await t.ingest("cf", "rating", "ICE", "human"); // 人が埋めた所も積むだけ (同じステップなので段階は動かない)
    await t.settle();
    t.driver.onMergeReturn({ observation_key: "obs-1", project_code: "ICE", merge_commit_sha: "a".repeat(40), branch: "mtdev", status: "queued" });
    await t.settle();
    await t.ingest("ig", "playtest-review");
    await t.settle();

    expect((await t.cc("gen5-stage")).map((row) => row.summary)).toEqual(["なし→1", "1→2", "2→8", "8→1"]);
    expect((await t.cc("gen5-cycle")).map((row) => row.summary)).toEqual(["周回 1 を開始 (なし→1)", "周回 2 を開始 (8→1)"]);
    expect((await t.cc("gen5-stage")).every((row) => row.origin === "system")).toBe(true);
  });

  it("同じ元の出来事を 2 度観測しても二重に積まない・数えない", async () => {
    const t = setup();
    await t.service.ingestEvent({ event_key: "ig-1", source: "ig", kind: "playtest-review", project_code: "ICE", origin: "ai", summary: "s" });
    await t.settle();
    t.driver.onEvent({ event_key: "ig-1", source: "ig", kind: "playtest-review", project_code: "ICE", target_key: null, origin: "ai", summary: "s", ref_url: null });
    await t.settle();
    expect(await t.cc("gen5-stage")).toHaveLength(1);
    expect(await t.cc("gen5-cycle")).toHaveLength(1);
  });

  it("Gen5 が無効なプロジェクトは何も積まない", async () => {
    const t = setup();
    await t.ingest("ig", "playtest-review", "Ai");
    await t.ingest("di", "improvement_proposal", "Ai");
    await t.settle();
    expect(await t.cc("gen5-stage")).toEqual([]);
    expect(await t.store.due(["proposal"], Number.MAX_SAFE_INTEGER, 10)).toEqual([]);
  });

  it("改善提案は cc:gen5-proposal を積んで振り分けジョブを作り、 採用は Actio のジョブ、 queued は再試遊のジョブ", async () => {
    const t = setup();
    await t.ingest("di", "improvement_proposal");
    await t.ingest("cf", "adoption");
    t.driver.onMergeReturn({ observation_key: "obs-1", project_code: "ICE", merge_commit_sha: "b".repeat(40), branch: "mtdev", status: "queued" });
    t.driver.onMergeReturn({ observation_key: "obs-2", project_code: "ICE", merge_commit_sha: "b".repeat(40), branch: "mtdev", status: "duplicate" });
    await t.settle();
    expect(await t.cc("gen5-proposal")).toHaveLength(1);
    const jobs = await t.store.due(["proposal", "adoption", "replay"], Number.MAX_SAFE_INTEGER, 10);
    expect(jobs.map((job) => job.kind).sort()).toEqual(["adoption", "proposal", "replay"]);
    expect(jobs.find((job) => job.kind === "replay")!.payload).toBe(JSON.stringify({ merge_commit_sha: "b".repeat(40), branch: "mtdev" }));
    expect(t.wake).toHaveBeenCalledTimes(3);
    // 同じ改善提案をもう一度観測してもジョブは増えない。
    const proposal = jobs.find((job) => job.kind === "proposal")!;
    t.driver.onEvent({ event_key: proposal.origin_key, source: "di", kind: "improvement_proposal", project_code: "ICE", target_key: null, origin: "ai", summary: "s", ref_url: null });
    await t.settle();
    expect(await t.store.due(["proposal"], Number.MAX_SAFE_INTEGER, 10)).toHaveLength(1);
  });

  it("Revisor への提出は review-started (ステップ 7)、 終局通知は review-verdict", async () => {
    const t = setup();
    t.driver.onReviewSubmitted({ id: "pr-1", number: 3, repository: "MELPOT/ICEUnityProjects", headRef: "feat/x", headSha: "c".repeat(40) });
    t.driver.onInject("revisor", "🔴 Revisor レビュー完了: MELPOT/ICEUnityProjects#3 はマージできません。", 100);
    t.driver.onInject("discord:1", "🔴 Revisor レビュー完了: MELPOT/ICEUnityProjects#3 はマージできません。", 101);
    await t.settle();
    expect((await t.cc("gen5-review-started")).map((row) => row.summary)).toEqual(["Revisor へローカル PR を提出しました: MELPOT/ICEUnityProjects#3 (feat/x)"]);
    expect((await t.cc("gen5-review-verdict")).map((row) => row.summary)).toEqual(["MELPOT/ICEUnityProjects#3: マージ不可 (要対応)"]);
    expect((await t.cc("gen5-stage")).map((row) => row.summary)).toEqual(["なし→7"]);
  });

  it("Cc が作った Actio のタスク (cc:gen5-actio-task) から実装のジョブを作る (D28・CC-GEN5-DRIVE-09)", async () => {
    const t = setup();
    // cc:* は Cc だけが積む (採用のジョブの記録) ので、 観測を直接渡す。
    const observed = (event_key: string, kind: string, project_code: string, source = "cc") =>
      t.driver.onEvent({ event_key, source, kind, project_code, target_key: "variant/1", origin: "system", summary: "Actio にタスクを作りました (t-1): x", ref_url: null });
    observed("cc:gen5-actio-task:a", "gen5-actio-task", "ICE");
    observed("cc:gen5-actio-task:a", "gen5-actio-task", "ICE");
    observed("cc:gen5-actio-task:b", "gen5-actio-task", "Ai");
    observed("at:task_created:1", "task_created", "ICE", "at");
    await t.settle();
    const jobs = await t.store.due(["implement"], Number.MAX_SAFE_INTEGER, 10);
    expect(t.warn.mock.calls).toEqual([]);
    expect(jobs.map((job) => job.project_code)).toEqual(["ICE"]);
    expect(jobs[0]!.origin_key).toBe("cc:gen5-actio-task:a");
    expect(t.wake).toHaveBeenCalledTimes(1);
  });
});
