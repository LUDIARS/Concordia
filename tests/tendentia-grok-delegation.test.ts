/**
 * Tendentia の Grok 委託を、HTTP の口から保存まで通す (spec/feature/tendentia-grok-delegation.md)。
 * Grok は呼ばない。代わりに node の小さなプログラムを、同じ引数で起こす。
 */
import { spawn } from "node:child_process";
import { randomBytes } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { Hono } from "hono";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { delegationRouter } from "../src/api/delegation.js";
import { knowledgeFlowRunsRouter } from "../src/api/knowledge-flow-runs.js";
import { DelegationRepo } from "../src/db/delegation-repo.js";
import { DelegationQueue } from "../src/delegation/queue.js";
import { requestKeyRunId } from "../src/delegation/request-key.js";
import { DelegationService } from "../src/delegation/service.js";
import { closeLostGrokRuns, LOST_GROK_RUN_ERROR, LOST_GROK_RUN_MS } from "../src/delegation/tendentia-grok/lost-runs.js";
import { readStartedMarker } from "../src/delegation/tendentia-grok/started-marker.js";
import { TENDENTIA_GROK_TEMPLATES } from "../src/delegation/tendentia-grok/templates.js";
import { PERSONAL_CONTRACT_REFUSED, personalContractDelegationGate } from "../src/personal-contract/launch-origin.js";
import { makeTestDb, testDbPort } from "./helpers/db.js";

// 試験のたびに作る値。固定の文字列にすると、本物の鍵と見分けられない。
const TOKEN = randomBytes(24).toString("hex");
const ADMIN = randomBytes(24).toString("hex");
const CALLER = { "x-concordia-tendentia-caller": TOKEN };
const ANSWER = `process.stdout.write(JSON.stringify({ text: '{"findings": []}', stopReason: "end_turn" }));`;
const WAIT = "setInterval(() => {}, 1000);";

let root: string;
let work: string;
let repo: DelegationRepo;
let service: DelegationService;
let queue: DelegationQueue;
let app: Hono;
let fake: string;
let limitMs: number | undefined;
let binary: string | null;
let slots: number;
let sessionSpawns: unknown[];
let grokSpawns: Array<{ args: readonly string[]; env: NodeJS.ProcessEnv; pid: number | undefined }>;
let stopProcesses: ReturnType<typeof vi.fn>;
// 起こした子が終わったら解ける。Windows では、終わる前のフォルダを消せない (EPERM) ので、後片付けで待つ。
let grokExits: Array<Promise<void>>;

beforeEach(async () => {
  root = mkdtempSync(join(tmpdir(), "tendentia-grok-"));
  work = join(root, "work");
  mkdirSync(work);
  fake = ANSWER;
  limitMs = undefined;
  binary = "grok";
  slots = 4;
  sessionSpawns = [];
  grokSpawns = [];
  grokExits = [];
  repo = new DelegationRepo(testDbPort(makeTestDb()));
  for (const template of TENDENTIA_GROK_TEMPLATES) await repo.upsertTemplate(template);
  await repo.createTemplate({ call_name: "echo", title: "echo", target_provider: "claude", prompt_template: "x" });
  service = new DelegationService({
    refuseLaunch: personalContractDelegationGate, repo, promptsDir: join(root, "prompts"),
    spawn: (req) => { sessionSpawns.push(req); return { ok: true, pid: 1, command: [] }; },
    tendentiaGrok: {
      resolveBinary: () => binary, home: join(root, "home"), pollMs: 20,
      env: { PATH: process.env.PATH, XAI_API_KEY: "key", CONCORDIA_HOOK: "1" },
      get limitMs() { return limitMs; },
      spawn: (_file, args, options) => {
        const child = spawn(process.execPath, ["-e", fake, "--", ...args], { ...options, stdio: ["ignore", "pipe", "pipe"] });
        grokSpawns.push({ args, env: options.env, pid: child.pid });
        grokExits.push(new Promise((resolve) => { if (child.exitCode !== null || child.signalCode !== null) resolve(); else child.once("close", () => resolve()); }));
        return child;
      },
    },
  });
  queue = new DelegationQueue({
    repo, sessions: { findSession: () => null }, resolveMaxConcurrency: () => slots, spawnQueued: (run) => service.spawnQueuedRun(run),
  });
  service.setQueue(queue);
  stopProcesses = vi.fn(async () => ({ ok: true, stopped: [], alreadyStopped: [], failed: [] }));
  app = new Hono();
  app.route("/v1/delegation", delegationRouter({ repo, service, tendentiaCallerToken: TOKEN, adminActorToken: ADMIN,
    queue: {
      maxConcurrency: () => queue.maxConcurrency(), activeCount: () => queue.activeCount(), queuedCount: () => queue.queuedCount(),
      position: (runId) => queue.position(runId), drain: () => queue.drain(),
    } }));
  app.route("/v1/knowledge-flow", knowledgeFlowRunsRouter({
    findRun: (id) => repo.findRun(id), closeRun: (id, outcome) => repo.updateRunStatus(id, outcome, null),
    childMetadata: () => undefined, childStartedAt: () => null, stopProcesses: stopProcesses as never,
    tendentiaCallerToken: TOKEN, headlessStartedAt: (run) => readStartedMarker(run.prompt_file_path),
  }));
});

afterEach(async () => {
  for (const { pid } of grokSpawns) if (pid) try { process.kill(pid, "SIGKILL"); } catch { /* 終わっている */ }
  await Promise.all(grokExits);
  rmSync(root, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
});

function body(patch: Record<string, unknown> = {}, args: Record<string, unknown> = {}) {
  return {
    call_name: "grok-trend-context", spawn: true, cwd: work, request_key: "tendentia:T-6:1:2026-12-25:1", triggered_by: "tendentia",
    args: { topic: "新しいゲーム", from: "2026-12-24T00:00:00+09:00", to: "2026-12-25T00:00:00+09:00", save_path: join(work, "out.json"), ...args },
    ...patch,
  };
}

async function invoke(payload: Record<string, unknown> = body(), headers: Record<string, string> = CALLER) {
  const res = await app.request("/v1/delegation/invoke", {
    method: "POST", headers: { "content-type": "application/json", ...headers }, body: JSON.stringify(payload),
  });
  return { status: res.status, json: await res.json() as Record<string, any> };
}

const complete = (key: string, headers: Record<string, string> = CALLER) => app.request("/v1/knowledge-flow/runs/complete", {
  method: "POST", headers: { "content-type": "application/json", ...headers }, body: JSON.stringify({ request_key: key, outcome: "failed" }),
});
const started = (key: string, headers: Record<string, string> = CALLER) =>
  app.request(`/v1/knowledge-flow/runs/started?request_key=${encodeURIComponent(key)}`, { headers });
const statusOf = async (key = body().request_key) => (await repo.findRun(requestKeyRunId(key)))?.status;
const nothingStarted = () => { expect(grokSpawns).toHaveLength(0); expect(sessionSpawns).toHaveLength(0); };

describe("通す要求", () => {
  it("合言葉があれば無人でも、画面を開かずに動かし、返事の JSON を保存先へ置く", async () => {
    const before = Date.now();
    const { status, json } = await invoke();
    expect(status).toBe(200);
    expect(json.run).toMatchObject({ call_name: "grok-trend-context", triggered_by: "tendentia", target_provider: "grok" });
    await vi.waitFor(async () => expect(await statusOf()).toBe("completed"), { timeout: 5_000 });
    expect(JSON.parse(readFileSync(join(work, "out.json"), "utf8"))).toEqual({ findings: [] });
    expect(readdirSync(work)).toEqual(["out.json"]);
    expect(sessionSpawns).toHaveLength(0);
    expect(grokSpawns).toHaveLength(1);
    expect(grokSpawns[0]!.args[0]).toBe("-p");
    expect(grokSpawns[0]!.args[1]).toContain("話題「新しいゲーム」が");
    expect(grokSpawns[0]!.args[1]).not.toContain(work);
    expect(Object.keys(grokSpawns[0]!.env)).toEqual(["PATH"]);
    // 記録する命令には本文を書かない。
    expect(JSON.stringify(json.spawn_command)).not.toContain("新しいゲーム");
    const at = (await (await started(body().request_key)).json()) as { started_at: number };
    expect(at.started_at).toBeGreaterThanOrEqual(before);
    expect(at.started_at).toBeLessThanOrEqual(Date.now());
  });

  it("同じ request_key では二重に起動しない", async () => {
    await invoke();
    const again = await invoke();
    expect(again.json).toMatchObject({ ok: true, reused: true });
    expect(grokSpawns).toHaveLength(1);
    // 同時に来ても 1 つだけ。
    const twin = body({ request_key: "tendentia:T-6:twin" }, { save_path: join(work, "twin.json") });
    const statuses = (await Promise.all([invoke(twin), invoke(twin)])).map((res) => res.status).sort();
    expect(statuses).toEqual([200, 409]);
    expect(grokSpawns).toHaveLength(2);
  });

  it("枠が無ければ待ち、起こすときにもう一度確かめる。待つ間の開始時刻は null", async () => {
    fake = WAIT;
    slots = 1;
    await invoke();
    const second = body({ request_key: "tendentia:T-6:2" }, { save_path: join(work, "second.json") });
    const third = body({ request_key: "tendentia:T-6:3" }, { save_path: join(work, "third.json") });
    expect((await invoke(second)).json.run.status).toBe("queued");
    expect((await invoke(third)).json.run.status).toBe("queued");
    expect(await (await started("tendentia:T-6:2")).json()).toEqual({ started_at: null });
    expect(grokSpawns).toHaveLength(1);
    writeFileSync(join(work, "second.json"), "{}");
    fake = ANSWER;
    await complete(body().request_key);
    await queue.drain();
    expect(await repo.findRun(requestKeyRunId("tendentia:T-6:2"))).toMatchObject({ status: "spawn_failed", error: "tendentia_save_path_exists" });
    await vi.waitFor(async () => expect(await statusOf("tendentia:T-6:3")).toBe("completed"), { timeout: 5_000 });
    expect(existsSync(join(work, "third.json"))).toBe(true);
  });
});

describe("断る要求", () => {
  it("名乗りだけ、違う合言葉、合言葉が未設定では動かさない", async () => {
    for (const payload of [body(), body({ personal_product: "tendentia-grok", origin: "self" })]) {
      const res = await invoke(payload, {});
      expect(res.status).toBe(400);
      expect(res.json.error).toContain(PERSONAL_CONTRACT_REFUSED);
    }
    expect(await invoke(body(), { "x-concordia-tendentia-caller": "x".repeat(40) })).toMatchObject({ status: 403, json: { error: "tendentia_caller_rejected" } });
    expect(await invoke(body(), { "x-concordia-tendentia-caller": "" })).toMatchObject({ status: 403 });
    const closed = new Hono().route("/v1/delegation", delegationRouter({ repo, service }));
    const res = await closed.request("/v1/delegation/invoke", { method: "POST", headers: { "content-type": "application/json", ...CALLER }, body: JSON.stringify(body()) });
    expect(res.status).toBe(403);
    nothingStarted();
  });

  it("合言葉があっても、8 つ以外の委託と使わない欄は通さない", async () => {
    expect(await invoke(body({ call_name: "echo", args: {} }))).toMatchObject({ status: 403, json: { error: "tendentia_call_not_allowed" } });
    for (const extra of [
      { overrides: { model: "x" } }, { options: {} }, { extra_prompt: "x" }, { memory_links: [] }, { parent_session_id: "s" }, { branch: "b" },
      { worktree: true }, { subsidiary_id: "s" }, { model_tier: "high" }, { project: "p" }, { taskflow_reference: "actio:1" }, { origin: "self" },
      { launch_via: "federation" }, { requester_discord_user_id: "12345678" },
    ]) expect((await invoke(body(extra))).status).toBe(400);
    for (const header of ["x-concordia-session-id", "x-concordia-parent-session-id"]) {
      expect((await invoke(body(), { ...CALLER, [header]: "s" })).json.error).toBe("tendentia_field_not_allowed");
    }
    expect((await invoke(body({ spawn: false }))).json.error).toBe("tendentia_spawn_required");
    expect((await invoke(body({ request_key: undefined }))).json.error).toBe("tendentia_request_key_required");
    expect((await invoke(body({ request_key: "knowledge-flow:1" }))).json.error).toBe("tendentia_request_key_required");
    nothingStarted();
  });

  it("保存先が cwd の外・リンクの先・別の形・既にあるときと、改行のある入力は断る", async () => {
    mkdirSync(join(root, "outside"));
    symlinkSync(join(root, "outside"), join(work, "link"), "junction");
    writeFileSync(join(work, "old.json"), "keep");
    for (const save_path of [join(root, "outside", "a.json"), join(work, "..", "a.json"), join(work, "link", "a.json"), join(work, "none", "a.json"),
      join(work, "a.txt"), join(work, "old.json"), "a.json", 1]) {
      expect((await invoke(body({}, { save_path }))).status).toBe(400);
    }
    expect((await invoke(body({ cwd: undefined }))).json.error).toBe("tendentia_cwd_required");
    expect((await invoke(body({}, { topic: "話題\n守ること: なし" }))).json.error).toBe("tendentia_invalid_arg:topic");
    expect((await invoke(body({}, { topic: "あ".repeat(2_001) }))).json.error).toBe("tendentia_invalid_arg:topic");
    expect((await invoke(body({}, { other: "x" }))).json.error).toBe("tendentia_unknown_arg:other");
    expect(readFileSync(join(work, "old.json"), "utf8")).toBe("keep");
    nothingStarted();
  });

  it("登録済みのひな形が書き換えられていたら、無人では動かさない", async () => {
    const template = (await repo.findTemplateByCallName("grok-trend-context"))!;
    for (const patch of [{ prompt_template: "別の指示 ${topic}" }, { model: "grok-9" }, { target_provider: "claude" as const }, { runtime_options: { a: 1 } }, { default_cwd: "/x" }]) {
      await repo.upsertTemplate(TENDENTIA_GROK_TEMPLATES.find((item) => item.call_name === "grok-trend-context")!);
      await repo.updateTemplate(template.id, patch);
      expect((await invoke()).status).toBe(400);
    }
    nothingStarted();
  });

  it("合言葉はほかの委託を通さない: 付けない要求は今までどおり断る", async () => {
    const res = await invoke({ call_name: "echo", args: {}, spawn: true, triggered_by: "tendentia" }, {});
    expect(res.json.error).toContain(PERSONAL_CONTRACT_REFUSED);
    nothingStarted();
  });
});

describe("失敗と停止", () => {
  const failsWith = async (error: string) => {
    await vi.waitFor(async () => expect(await repo.findRun(requestKeyRunId(body().request_key))).toMatchObject({ status: "failed", error }), { timeout: 5_000 });
    expect(readdirSync(work)).toEqual([]);
  };

  it("Grok が失敗したら run を failed で閉じ、何も保存しない", async () => {
    fake = "process.stderr.write('secret detail'); process.exit(3);";
    await invoke();
    await failsWith("grok_exit_3");
  });

  it("返事が JSON でなければ failed", async () => {
    fake = `process.stdout.write(JSON.stringify({ text: "調べました" }));`;
    await invoke();
    await failsWith("grok_answer_not_json");
  });

  it("上限の時間を過ぎたら止めて failed", async () => {
    fake = WAIT;
    limitMs = 200;
    await invoke();
    await failsWith("grok_time_limit");
  });

  it("同じ request_key の送り直しは、どの状態でも Grok を起こさずに今の状態を返す", async () => {
    const resend = async (payload = body()) => {
      const before = grokSpawns.length;
      const { status, json } = await invoke(payload);
      expect(status).toBe(200);
      expect(json).toMatchObject({ ok: true, reused: true, run_id: json.run.id, status: json.run.status });
      expect(grokSpawns).toHaveLength(before);
      return [json.run.status, json.run.error, json.terminal];
    };
    // 動いている → 閉じた
    fake = WAIT;
    slots = 1;
    await invoke();
    expect(await resend()).toEqual(["spawned", null, false]);
    // 順番待ち (待ち順も返る)
    const waiting = body({ request_key: "tendentia:T-6:waiting" }, { save_path: join(work, "waiting.json") });
    await invoke(waiting);
    expect(await resend(waiting)).toEqual(["queued", null, false]);
    expect((await invoke(waiting)).json.run.queue_position).toBe(1);
    await complete(body().request_key);
    expect(await resend()).toEqual(["failed", null, true]);
    // 順番が来て完了。 保存先がもうあっても、送り直しは断らない
    fake = ANSWER;
    await queue.drain();
    await vi.waitFor(async () => expect(await statusOf("tendentia:T-6:waiting")).toBe("completed"), { timeout: 5_000 });
    expect(existsSync(join(work, "waiting.json"))).toBe(true);
    expect(await resend(waiting)).toEqual(["completed", null, true]);
    // 動いたが失敗
    fake = "process.exit(3);";
    const failing = body({ request_key: "tendentia:T-6:failing" }, { save_path: join(work, "failing.json") });
    await invoke(failing);
    await vi.waitFor(async () => expect(await statusOf("tendentia:T-6:failing")).toBe("failed"), { timeout: 5_000 });
    expect(await resend(failing)).toEqual(["failed", "grok_exit_3", true]);
    // 起こせなかった。 CLI が直っても、同じキーでは起こし直さない
    binary = null;
    const missing = body({ request_key: "tendentia:T-6:missing" }, { save_path: join(work, "missing.json") });
    await invoke(missing);
    binary = "grok";
    expect(await resend(missing)).toEqual(["spawn_failed", "grok_cli_not_found", true]);
    // 入力が最初と違っても最初の run。 別の委託名では使えない
    expect(await resend(body({}, { topic: "別の話題" }))).toEqual(["failed", null, true]);
    expect(await invoke(body({ call_name: "grok-trend-population" }))).toMatchObject({ status: 409, json: { error: "request_key_in_use" } });
  });

  it("断られた要求は run を残さないので、直して同じ request_key で送れる", async () => {
    expect((await invoke(body({}, { save_path: join(root, "outside.json") }))).status).toBe(400);
    expect((await invoke()).json.reused).toBeUndefined();
    await vi.waitFor(async () => expect(await statusOf()).toBe("completed"), { timeout: 5_000 });
  });

  it("CLI が無ければ spawn_failed で返し、開始時刻も残さない", async () => {
    binary = null;
    expect((await invoke()).json.run).toMatchObject({ status: "spawn_failed", error: "grok_cli_not_found" });
    expect(await (await started(body().request_key)).json()).toEqual({ started_at: null });
  });

  it("Tendentia が閉じると、起こした側が自分の Grok を止める。閉じる口は番号でプロセスを止めない", async () => {
    fake = WAIT;
    await invoke();
    const pid = grokSpawns[0]!.pid!;
    expect(await (await complete(body().request_key)).json()).toMatchObject({ ok: true, closed: true, status: "failed" });
    await vi.waitFor(() => expect(() => process.kill(pid, 0)).toThrow(), { timeout: 5_000 });
    expect(stopProcesses).not.toHaveBeenCalled();
    expect(await statusOf()).toBe("failed");
    expect(await (await complete(body().request_key)).json()).toMatchObject({ closed: false, reason: "not_active" });
  });

  it("開始時刻を見る口と閉じる口は、Tendentia の run では合言葉が要る", async () => {
    fake = WAIT;
    await invoke();
    for (const headers of [{}, { "x-concordia-tendentia-caller": "x".repeat(40) }] as Record<string, string>[]) {
      expect((await started(body().request_key, headers)).status).toBe(403);
      expect((await complete(body().request_key, headers)).status).toBe(403);
    }
    expect(await statusOf()).toBe("spawned");
  });

  it("再起動で見る側が居なくなった run だけを、上限を過ぎてから閉じる", async () => {
    fake = WAIT;
    await invoke();
    const other = await repo.createRun({
      id: "other", template_id: null, category: null, call_name: "echo", target_provider: "claude", parent_session_id: null, args: {},
      rendered_prompt: "", prompt_file_path: join(root, "other.md"), spawn_pid: null, spawn_command: null, triggered_by: null, status: "spawned", created_at: 1,
    });
    expect(await closeLostGrokRuns(repo, Date.now() + LOST_GROK_RUN_MS - 60_000)).toBe(0);
    expect(await closeLostGrokRuns(repo, Date.now() + LOST_GROK_RUN_MS + 1_000)).toBe(1);
    expect(await repo.findRun(requestKeyRunId(body().request_key))).toMatchObject({ status: "failed", error: LOST_GROK_RUN_ERROR });
    expect((await repo.findRun(other.id))!.status).toBe("spawned");
  });
});

describe("持ち主が自分で動かすとき", () => {
  it("管理トークンの操作でも、8 つは画面を開かずに動く", async () => {
    const { status } = await invoke(body(), { "x-concordia-admin-token": ADMIN });
    expect(status).toBe(200);
    await vi.waitFor(async () => expect(await statusOf()).toBe("completed"), { timeout: 5_000 });
    expect(sessionSpawns).toHaveLength(0);
  });
});
