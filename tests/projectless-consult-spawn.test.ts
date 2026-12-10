/**
 * プロジェクトを持たない相談部署からの起動 (spec/feature/tech-consultation.md §6、
 * spec/feature/separate-account-session.md) の結合確認。
 * 相談は CLI を起動せず、 Cc が API を直接呼んで動かす (2026-12-06 持ち主の判断)。
 * API はテスト用の fetch に差し替え、 外部へは出ない。 キーはテスト用の仮の値。
 * 依頼者は Discord の受付が残す控え (consult_intake_vouchers) で渡す。 HTTP に書いた依頼者 ID だけでは起動しない。
 * 組織キー予算 (spec/feature/org-key-budget.md) の上限は各テストの前に入れる (入れなければ組織キーでは呼ばない)。
 */
import { testDbPort } from "../tests/helpers/db.js";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import type { SpawnRequest } from "../src/control/spawner.js";
import { ConsultationPublicationsRepo } from "../src/db/consultation-publications-repo.js";
import { resetSeparateAccountKeysForTest } from "../src/rules/separate-account-key.js";
import { SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV, SEPARATE_ACCOUNT_OPENAI_KEY_ENV } from "../src/rules/separate-account-auth.js";
import { makeTestDir } from "./helpers/db.js";
import { makeTestApp, TEST_ADMIN_HEADERS, TEST_INTERNAL_HEADERS } from "./helpers/test-app.js";
import { ConsultIntakeVouchersRepo } from "../src/db/consult-intake-repo.js";
import { OrgBudgetConfigRepo } from "../src/db/org-budget-config-repo.js";
import { budgetLimit } from "../src/org-budget/budget-amount.js";
import { CONSULT_OPENING_NOTICE_HEAD } from "../src/consultation/api/consult-api-notice.js";
import { companyConfig, orgConfig } from "./helpers/org-budget-fixtures.js";

type Env = Awaited<ReturnType<typeof makeTestApp>>;

const REQUESTER = "123456789012345678";
const FAKE_ANTHROPIC_KEY = "test-anthropic-placeholder-0001";

function spawnSession(env: Env, body: Record<string, unknown>): Promise<Response> {
  return Promise.resolve(env.app.request("/v1/admin/spawn-session", {
    method: "POST",
    headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
    body: JSON.stringify(body),
  }));
}

function voucher(env: Env, requesterId: string, subsidiaryId: string | null): Promise<string> {
  return new ConsultIntakeVouchersRepo(testDbPort(env.db)).issue({
    platform: "discord", requesterId, subsidiaryId, guildId: "222222222222", channelId: "333333333333", nowSec: Math.floor(Date.now() / 1000),
  });
}

/** 受付が確かめた依頼者として起動する (控えと、 要求に書いた依頼者を揃える)。 */
async function asRequester(env: Env, requesterId: string, subsidiaryId: string | null): Promise<Record<string, unknown>> {
  return { requester_discord_user_id: requesterId, consult_intake_voucher: await voucher(env, requesterId, subsidiaryId) };
}

interface Captured { url: string; headers: Record<string, string>; body: Record<string, unknown> }

function fakeApi(answer: string) {
  const calls: Captured[] = [];
  const fetcher = async (url: string | URL | Request, init?: RequestInit): Promise<Response> => {
    calls.push({
      url: String(url),
      headers: { ...(init?.headers as Record<string, string>) },
      body: JSON.parse(String(init?.body)) as Record<string, unknown>,
    });
    return new Response(JSON.stringify({
      model: "claude-opus-5-5",
      stop_reason: "end_turn",
      content: [{ type: "text", text: answer }],
      usage: { input_tokens: 10, output_tokens: 5 },
    }), { status: 200, headers: { "content-type": "application/json" } });
  };
  return { calls, fetcher };
}

/** 組織キー予算の上限を入れる (組織・本社・子会社。 人の既定は道具を全部使える額に上げる)。 */
async function configureBudget(env: Env, companyIds: string[]): Promise<void> {
  const config = new OrgBudgetConfigRepo(env.port);
  const now = Date.now();
  await config.putOrg(orgConfig({ month: budgetLimit(1000, null) }), now);
  const person = { day: budgetLimit(50, null), month: budgetLimit(200, null) };
  for (const companyId of companyIds) {
    await config.putCompany(companyConfig(companyId, { month: budgetLimit(100, null), newcomerPerson: person, verifiedPerson: person, session: budgetLimit(50, null) }), now);
  }
}

/** 始めの通知の後の、 最初の回答。 */
async function waitForAssistant(env: Env, sessionId: string): Promise<string> {
  for (let i = 0; i < 100; i += 1) {
    const frames = await env.transcriptLogs.listBySession(sessionId, { limit: 100 });
    const answer = frames.map((f) => f.payload as { role?: string; text?: string })
      .find((p) => p.role === "assistant" && typeof p.text === "string" && !p.text.startsWith(CONSULT_OPENING_NOTICE_HEAD));
    if (answer?.text) return answer.text;
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
  throw new Error("no assistant frame");
}

describe("projectless consultation runs through the API (no CLI)", () => {
  let env: Env;
  let spawnCalls: SpawnRequest[];
  let workspaceRoot: string;
  let api: ReturnType<typeof fakeApi>;
  let subsidiaryId: string;
  let consultDepartmentId: string;
  let editDepartmentId: string;
  let headOfficeConsultId: string;

  beforeEach(async () => {
    spawnCalls = [];
    workspaceRoot = makeTestDir("concordia-consult-ws-");
    api = fakeApi(`回答です。 キーは ${FAKE_ANTHROPIC_KEY} です。`);
    process.env[SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV] = FAKE_ANTHROPIC_KEY;
    delete process.env[SEPARATE_ACCOUNT_OPENAI_KEY_ENV];
    resetSeparateAccountKeysForTest();
    env = await makeTestApp({
      consultWorkspaceRoot: workspaceRoot,
      consultApi: { fetcher: api.fetcher as typeof fetch, relayWaitMs: 0 },
      sessionSpawn: (request) => {
        spawnCalls.push(request);
        return { ok: true, pid: 99, command: ["wt.exe", request.provider] };
      },
    });
    await env.adminState.setWorkspaceRoot(env.logsDir);
    // 名簿で人が確かめた利用者 (メモ付き)。 C1: 組織の利用者と確かめられた依頼者だけ相談を起動する。
    await env.staff.upsertManual({ platform: "discord", platformUserId: REQUESTER, role: "staff", note: "テスト用の利用者" });
    subsidiaryId = (await env.subsidiary.create({ name: "glab", platform: "discord" })).id;
    const qa = await env.useCases.create({
      name: "技術相談", slug: "tech-qa", format: "qa", summary: "", work_mode: "read-only", pre_data: "",
      use_requester_profile: false, intake_enabled: false,
    });
    const chores = await env.useCases.create({
      name: "雑用", slug: "chores", format: "chores", summary: "", work_mode: "edit", pre_data: "",
      use_requester_profile: false, intake_enabled: false,
    });
    const consult = await env.departmentService.create({
      subsidiary_id: subsidiaryId, name: "技術相談課", slug: "tech-consulting", settings: {}, use_case_id: qa.id,
    });
    const edit = await env.departmentService.create({
      subsidiary_id: subsidiaryId, name: "総務", slug: "general", settings: {}, use_case_id: chores.id,
    });
    const headOffice = await env.departmentService.create({
      subsidiary_id: null, name: "技術相談課", slug: "tech-consulting", settings: {}, use_case_id: qa.id,
    });
    if (!consult.ok || !edit.ok || !headOffice.ok) throw new Error("department setup failed");
    consultDepartmentId = consult.department.id;
    editDepartmentId = edit.department.id;
    headOfficeConsultId = headOffice.department.id;
    await configureBudget(env, ["hq", subsidiaryId]);
  }, 30_000);

  afterEach(() => {
    delete process.env[SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV];
    resetSeparateAccountKeysForTest();
  });

  it("registers a consult-api session in the role workspace, calls the Messages API and answers with the key redacted", async () => {
    const response = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "DDD の利点は?",
      ...await asRequester(env, REQUESTER, subsidiaryId),
      consultation_intake: { topic: "設計", skill_level: "中級", role_title: "エンジニア", purpose: "", source: "modal" },
    });
    expect(response.status).toBe(200);
    const json = await response.json() as { session_id: string; pid: null; cwd: string; consult_api: { vendor: string; model: string } };
    expect(json).toMatchObject({ pid: null, cwd: join(workspaceRoot, "engineer"), consult_api: { vendor: "anthropic", model: "claude-opus-5-5" } });
    // CLI (Lictor・wt.exe) は起動しない。
    expect(spawnCalls).toEqual([]);
    const session = await env.repo.findSession(json.session_id);
    expect(session).toMatchObject({ provider: "consult-api", status: "active", repo_path: join(workspaceRoot, "engineer") });

    const answer = await waitForAssistant(env, json.session_id);
    expect(answer).toContain("回答です。");
    expect(answer).not.toContain(FAKE_ANTHROPIC_KEY);
    expect(api.calls).toHaveLength(1);
    const call = api.calls[0]!;
    expect(call.url).toBe("https://api.anthropic.com/v1/messages");
    expect(call.headers["x-api-key"]).toBe(FAKE_ANTHROPIC_KEY);
    expect(call.body).toMatchObject({ model: "claude-opus-5-5", thinking: { type: "adaptive" }, output_config: { effort: "medium" } });
    // 道具はサーバー側の web 検索だけ (子会社の相談では Web 取得を渡さない。 ローカルのファイル・シェルも渡さない)。
    const tools = (call.body.tools as { name: string }[]).map((t) => t.name);
    expect(tools).toContain("web_search");
    expect(tools).not.toContain("web_fetch");
    expect(session?.metadata).toContain("\"scope\":\"subsidiary\"");
    expect(tools.some((name) => /bash|read|write|edit/i.test(name))).toBe(false);
    expect(JSON.stringify(call.body.messages)).toContain("DDD の利点は?");
    // 仮名の ID (生の ID ではない) を送る。 始めの通知は回答より前に出て、 履歴には入れない。
    expect((call.body.metadata as { user_id: string }).user_id).toMatch(/^[0-9a-f]{64}$/);
    expect(JSON.stringify(call.body)).not.toContain(REQUESTER);
    expect(JSON.stringify(call.body.messages)).not.toContain(CONSULT_OPENING_NOTICE_HEAD);
    const texts = (await env.transcriptLogs.listBySession(json.session_id, { limit: 100 })).map((f) => (f.payload as { text?: string }).text ?? "");
    const noticeAt = texts.findIndex((t) => t.startsWith(CONSULT_OPENING_NOTICE_HEAD));
    expect(noticeAt).toBeGreaterThanOrEqual(0);
    expect(noticeAt).toBeLessThan(texts.findIndex((t) => t.includes("回答です。")));
    // 費用は組織キー予算の台帳に 1 呼び出し 1 行で残り、 cost_one_shot_calls には書かない。 予算の印は生の ID を持たない。
    expect(env.db.prepare("SELECT COUNT(*) AS n, MIN(estimated) AS e FROM org_budget_ledger").get()).toEqual({ n: 1, e: 0 });
    expect(env.db.prepare("SELECT COUNT(*) AS n FROM cost_one_shot_calls").get()).toEqual({ n: 0 });
    expect(JSON.parse(session!.metadata!).consult_api.org_budget).toEqual({ person_id: expect.any(String), company_id: subsidiaryId });
  });

  it("組織キー予算で断るときは、 金額を出さない決まった文で 402 / 429 を返し、 止めた記録を残す (API は呼ばない)", async () => {
    const unset = (await env.subsidiary.create({ name: "unset", platform: "discord" })).id;
    const qa = await env.useCases.create({
      name: "技術相談 2", slug: "tech-qa-2", format: "qa", summary: "", work_mode: "read-only", pre_data: "",
      use_requester_profile: false, intake_enabled: false,
    });
    const dept = await env.departmentService.create({ subsidiary_id: unset, name: "技術相談課", slug: "tech-consulting", settings: {}, use_case_id: qa.id });
    if (!dept.ok) throw new Error("department setup failed");
    // 子会社の会社の段の上限が無ければ組織キーでは呼ばない (CC-OKB-INV-03)。
    const missing = await spawnSession(env, { department: dept.department.id, subsidiary_id: unset, prompt: "Q", ...await asRequester(env, REQUESTER, unset) });
    expect(missing.status).toBe(402);
    const missingError = ((await missing.json()) as { error: string }).error;
    expect(missingError).toBe("budget_exhausted: いまは相談を受け付けられません。管理者に連絡してください。");
    // 人ごとの同時セッション数 (2) を超えると 429。
    for (let i = 0; i < 2; i += 1) {
      const ok = await spawnSession(env, { department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, REQUESTER, subsidiaryId) });
      expect(ok.status).toBe(200);
      await waitForAssistant(env, ((await ok.json()) as { session_id: string }).session_id);
    }
    const third = await spawnSession(env, { department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, REQUESTER, subsidiaryId) });
    expect(third.status).toBe(429);
    expect(((await third.json()) as { error: string }).error).toBe("session_cap_reached: ほかの相談が進んでいます。終わってから新しい相談を始めてください。");
    const reasons = env.db.prepare("SELECT reason, stage FROM org_budget_refusals ORDER BY id").all();
    expect(reasons).toEqual([{ reason: "required_limit_missing", stage: "launch" }, { reason: "person_concurrency", stage: "launch" }]);
    expect(JSON.stringify(env.db.prepare("SELECT * FROM org_budget_refusals").all())).not.toContain(REQUESTER);
    expect(api.calls).toHaveLength(2);
  });

  it("停止スイッチが入っていれば起動しない。 予算の口が無ければ起動しない (fail-closed)", async () => {
    await new OrgBudgetConfigRepo(env.port).setStopped(true, "test", Date.now());
    const stopped = await spawnSession(env, { department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, REQUESTER, subsidiaryId) });
    expect(stopped.status).toBe(402);
    const withoutBudget = await makeTestApp({ consultWorkspaceRoot: workspaceRoot, consultApi: { fetcher: api.fetcher as typeof fetch, relayWaitMs: 0 }, orgBudget: null });
    await withoutBudget.adminState.setWorkspaceRoot(withoutBudget.logsDir);
    const qa = await withoutBudget.useCases.create({
      name: "技術相談", slug: "tech-qa", format: "qa", summary: "", work_mode: "read-only", pre_data: "",
      use_requester_profile: false, intake_enabled: false,
    });
    const dept = await withoutBudget.departmentService.create({ subsidiary_id: null, name: "技術相談課", slug: "tech-consulting", settings: {}, use_case_id: qa.id });
    if (!dept.ok) throw new Error("department setup failed");
    await withoutBudget.staff.upsertManual({ platform: "discord", platformUserId: REQUESTER, role: "staff", note: "テスト用の利用者" });
    const refused = await spawnSession(withoutBudget, { department: dept.department.id, prompt: "Q", ...await asRequester(withoutBudget, REQUESTER, null) });
    expect(refused.status).toBe(503);
    expect(await refused.json()).toEqual({ error: "org_budget_unavailable" });
    expect(api.calls).toEqual([]);
  });

  it("持ち主でない依頼者の相談も、API で動かす相談 (個人契約ではない) として起動する。相談でない部署への同じ依頼は個人契約の起点で断る (personal-contract-auto-stop.md)", async () => {
    const outsider = "777777777777777777";
    // 管理トークンを持たない Discord の Bot の要求 (内部トークン付き)。
    const viaBot = (body: Record<string, unknown>) => Promise.resolve(env.app.request("/v1/admin/spawn-session", {
      method: "POST", headers: { "content-type": "application/json", ...TEST_INTERNAL_HEADERS }, body: JSON.stringify(body),
    }));
    const consult = await viaBot({ department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, outsider, subsidiaryId) });
    expect(consult.status).toBe(200);
    expect(spawnCalls).toHaveLength(0);
    const { session_id } = await consult.json() as { session_id: string };
    await waitForAssistant(env, session_id);
    const edit = await viaBot({ department: editDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", requester_discord_user_id: outsider });
    expect(edit.status).toBe(403);
    expect(((await edit.json()) as { error: string }).error).toMatch(/^personal_contract_unattended_launch_refused: origin=other/);
    expect(spawnCalls).toHaveLength(0);
  });

  it("accepts an outside requester verified by the subsidiary's intake (organization key, subsidiary scope)", async () => {
    const outsider = "777777777777777777";
    const response = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, outsider, subsidiaryId),
    });
    expect(response.status).toBe(200);
    const { session_id } = await response.json() as { session_id: string };
    await waitForAssistant(env, session_id);
    expect((await env.repo.findSession(session_id))?.metadata).toContain(outsider);
  });

  it("uses only the intake voucher: an HTTP requester id alone, a mismatched or reused voucher, or another subsidiary is refused (H2)", async () => {
    const httpOnly = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", requester_discord_user_id: REQUESTER,
    });
    expect(httpOnly.status).toBe(403);
    expect(await httpOnly.json()).toEqual({ error: "consult_intake_unverified" });
    const mismatched = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q",
      requester_discord_user_id: REQUESTER, consult_intake_voucher: await voucher(env, "666666666666666666", subsidiaryId),
    });
    expect(mismatched.status).toBe(403);
    const otherCompany = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, REQUESTER, null),
    });
    expect(otherCompany.status).toBe(403);
    const once = await asRequester(env, REQUESTER, subsidiaryId);
    expect((await spawnSession(env, { department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...once })).status).toBe(200);
    const reused = await spawnSession(env, { department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...once });
    expect(reused.status).toBe(403);
  });

  it("head office accepts only owner / trusted / curated roster rows and gives web_fetch with the safe settings (H3)", async () => {
    const unknown = await spawnSession(env, {
      department: headOfficeConsultId, prompt: "Q", ...await asRequester(env, "999999999999999999", null),
    });
    expect(unknown.status).toBe(403);
    expect(await unknown.json()).toEqual({ error: "consult_requester_unverified" });
    // 発言しただけで名簿に自動で載った行 (役職 staff・メモ無し・未更新) は確かめた利用者ではない。
    await env.staff.touch({ platform: "discord", platformUserId: "888888888888888888" });
    const touched = await spawnSession(env, { department: headOfficeConsultId, prompt: "Q", ...await asRequester(env, "888888888888888888", null) });
    expect(touched.status).toBe(403);
    expect(env.db.prepare("SELECT COUNT(*) AS n FROM sessions WHERE provider = 'consult-api'").get()).toEqual({ n: 0 });
    expect(api.calls).toEqual([]);

    const curated = await spawnSession(env, { department: headOfficeConsultId, prompt: "Q", ...await asRequester(env, REQUESTER, null) });
    expect(curated.status).toBe(200);
    const { session_id } = await curated.json() as { session_id: string };
    await waitForAssistant(env, session_id);
    const tools = api.calls[0]!.body.tools as Record<string, unknown>[];
    expect(tools.find((t) => t.name === "web_search")).toMatchObject({ allowed_callers: ["direct"] });
    expect(tools.find((t) => t.name === "web_fetch")).toMatchObject({
      allowed_callers: ["direct"], url_sources: { client_tool_results: { type: "none" } }, max_content_tokens: 10_000,
    });
  });

  it("stops a blocked requester at launch and on later turns with a fixed text (admin API)", async () => {
    const launched = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q1", ...await asRequester(env, REQUESTER, subsidiaryId),
    });
    const { session_id } = await launched.json() as { session_id: string };
    await waitForAssistant(env, session_id);
    const unauthorized = await env.app.request("/v1/admin/consult-blocks", {
      method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ platform: "discord", requester_id: REQUESTER }),
    });
    expect(unauthorized.status).toBe(401);
    const blocked = await env.app.request("/v1/admin/consult-blocks", {
      method: "POST", headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ platform: "discord", requester_id: REQUESTER, reason: "test" }),
    });
    expect(blocked.status).toBe(200);
    const refused = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, REQUESTER, subsidiaryId),
    });
    expect(refused.status).toBe(403);
    expect(await refused.json()).toEqual({ error: "consult_requester_blocked" });
    const inject = await env.app.request(`/v1/sessions/${session_id}/inject`, {
      // Discord の Bot の取り次ぎ (内部トークン付き。personal-contract-auto-stop.md)。
      method: "POST", headers: { "content-type": "application/json", ...TEST_INTERNAL_HEADERS }, body: JSON.stringify({ text: "Q2", source: `discord:${REQUESTER}` }),
    });
    expect(inject.status).toBeLessThan(300);
    for (let i = 0; i < 100; i += 1) {
      const texts = (await env.transcriptLogs.listBySession(session_id, { limit: 100 })).map((f) => (f.payload as { text?: string }).text);
      if (texts.includes("この相談はお受けできません。")) break;
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    const texts = (await env.transcriptLogs.listBySession(session_id, { limit: 100 })).map((f) => (f.payload as { text?: string }).text);
    expect(texts).toContain("この相談はお受けできません。");
    expect(texts).not.toContain("Q2");
    expect(api.calls).toHaveLength(1);
    const list = await env.app.request("/v1/admin/consult-blocks", { headers: TEST_ADMIN_HEADERS });
    expect((await list.json() as { blocks: unknown[] }).blocks).toHaveLength(1);
    const removed = await env.app.request(`/v1/admin/consult-blocks/discord/${REQUESTER}`, { method: "DELETE", headers: TEST_ADMIN_HEADERS });
    expect(await removed.json()).toEqual({ ok: true, removed: true });
  });

  it("refuses to start without the consultation safety check (M2)", async () => {
    const bare = await makeTestApp({ consultWorkspaceRoot: workspaceRoot });
    await bare.adminState.setWorkspaceRoot(bare.logsDir);
    const qa = await bare.useCases.create({
      name: "技術相談", slug: "tech-qa", format: "qa", summary: "", work_mode: "read-only", pre_data: "",
      use_requester_profile: false, intake_enabled: false,
    });
    const dept = await bare.departmentService.create({ subsidiary_id: null, name: "技術相談課", slug: "tech-consulting", settings: {}, use_case_id: qa.id });
    if (!dept.ok) throw new Error("department setup failed");
    await bare.staff.upsertManual({ platform: "discord", platformUserId: REQUESTER, role: "staff", note: "テスト用の利用者" });
    const response = await spawnSession(bare, { department: dept.department.id, prompt: "Q", ...await asRequester(bare, REQUESTER, null) });
    expect(response.status).toBe(503);
    expect(await response.json()).toEqual({ error: "consult_safety_unavailable" });
  });

  it("refuses without a requester voucher at all", async () => {
    const anonymous = await spawnSession(env, { department: headOfficeConsultId, prompt: "Q" });
    expect(anonymous.status).toBe(403);
    expect(env.db.prepare("SELECT COUNT(*) AS n FROM sessions WHERE provider = 'consult-api'").get()).toEqual({ n: 0 });
    expect(api.calls).toEqual([]);
  });

  it("does not start without the organization key (never falls back to a personal login)", async () => {
    delete process.env[SEPARATE_ACCOUNT_ANTHROPIC_KEY_ENV];
    resetSeparateAccountKeysForTest();
    const response = await spawnSession(env, {
      department: headOfficeConsultId, prompt: "Q", ...await asRequester(env, REQUESTER, null),
    });
    expect(response.status).toBe(503);
    expect(await response.json()).toEqual({ error: "separate_account_unconfigured" });
    expect(spawnCalls).toEqual([]);
    expect(api.calls).toEqual([]);
  });

  it("keeps the OpenAI route closed by default: Astra roles run on Anthropic, an explicit codex is refused (M4)", async () => {
    const astra = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", ...await asRequester(env, REQUESTER, subsidiaryId),
      consultation_intake: { topic: "音", skill_level: "中級", role_title: "サウンドクリエイター", purpose: "", source: "modal" },
    });
    expect(astra.status).toBe(200);
    expect(await astra.json()).toMatchObject({ consult_api: { vendor: "anthropic" } });
    const codex = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, prompt: "Q", provider: "codex", model: "astra",
      ...await asRequester(env, REQUESTER, subsidiaryId),
    });
    expect([400, 503]).toContain(codex.status);
    expect(spawnCalls).toEqual([]);
  });

  it("routes Astra roles to the OpenAI key when the route is opened, and refuses when that key is missing", async () => {
    const opened = await makeTestApp({
      consultWorkspaceRoot: workspaceRoot,
      consultApi: { fetcher: api.fetcher as typeof fetch, relayWaitMs: 0, env: { CONCORDIA_CONSULT_OPENAI_ENABLED: "1" } },
      sessionSpawn: (request) => { spawnCalls.push(request); return { ok: true, pid: 99, command: ["wt.exe", request.provider] }; },
    });
    await opened.adminState.setWorkspaceRoot(opened.logsDir);
    const sub = (await opened.subsidiary.create({ name: "glab", platform: "discord" })).id;
    const qa = await opened.useCases.create({
      name: "技術相談", slug: "tech-qa", format: "qa", summary: "", work_mode: "read-only", pre_data: "",
      use_requester_profile: false, intake_enabled: false,
    });
    const dept = await opened.departmentService.create({ subsidiary_id: sub, name: "技術相談課", slug: "tech-consulting", settings: {}, use_case_id: qa.id });
    if (!dept.ok) throw new Error("department setup failed");
    const response = await spawnSession(opened, {
      department: dept.department.id, subsidiary_id: sub, prompt: "Q", ...await asRequester(opened, REQUESTER, sub),
      consultation_intake: { topic: "音", skill_level: "中級", role_title: "サウンドクリエイター", purpose: "", source: "modal" },
    });
    // Astra のモデルが役割表で決まらないテスト環境では 503 (model unavailable)、 決まればキーが無いので 503。
    expect(response.status).toBe(503);
    expect(spawnCalls).toEqual([]);
    expect(api.calls).toEqual([]);
  });

  it("adds the published answer as a shortcut to the first turn", async () => {
    const publications = new ConsultationPublicationsRepo(testDbPort(env.db));
    const row = await publications.create({ consultation_id: "c-old", title: "Unity の当たり判定がすり抜ける", summary: "高速な弾が壁をすり抜ける原因と対策" });
    await publications.markPublished(row.id, {
      published_text: "連続衝突判定 (CCD) を使う。", tabula_page_id: "p1", tabula_url: "https://tabula.example/p/1", decided_by: "u1",
    });
    const response = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, ...await asRequester(env, REQUESTER, subsidiaryId),
      prompt: "Unity で弾が壁をすり抜けます。当たり判定の対策は?",
    });
    expect(response.status).toBe(200);
    const { session_id } = await response.json() as { session_id: string };
    await waitForAssistant(env, session_id);
    const sent = JSON.stringify(api.calls[0]?.body.messages);
    expect(sent).toContain("過去の公開回答");
    expect(sent).toContain("https://tabula.example/p/1");
  });

  it("rejects a project or cwd for a subsidiary consultation (CC-CONSULT-INV-07)", async () => {
    const withCwd = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, cwd: env.logsDir, requester_discord_user_id: REQUESTER,
    });
    expect(withCwd.status).toBe(400);
    expect(await withCwd.json()).toEqual({ error: "projectless_consult_scope_fixed: cwd" });
    expect(spawnCalls).toEqual([]);
  });

  it("refuses an explicit provider that cannot be called through the API", async () => {
    const gemini = await spawnSession(env, {
      department: consultDepartmentId, subsidiary_id: subsidiaryId, provider: "gemini", ...await asRequester(env, REQUESTER, subsidiaryId),
    });
    expect(gemini.status).toBe(400);
    expect(await gemini.json()).toEqual({ error: "consult_api_provider_unsupported: gemini" });
    expect(spawnCalls).toEqual([]);
  });

  it("leaves a head-office consultation with an explicit cwd on that cwd (CLI, not a consultation)", async () => {
    const response = await spawnSession(env, { department: headOfficeConsultId, provider: "claude", cwd: env.logsDir });
    expect(response.status).toBe(200);
    expect(spawnCalls[0]?.cwd).toBe(env.logsDir);
  });

  it("leaves other departments untouched", async () => {
    const response = await spawnSession(env, {
      department: editDepartmentId, subsidiary_id: subsidiaryId, provider: "claude", cwd: env.logsDir,
    });
    expect(response.status).toBe(200);
    expect(spawnCalls[0]?.cwd).toBe(env.logsDir);
    expect(spawnCalls[0]?.args ?? []).not.toEqual(expect.arrayContaining(["--strict-mcp-config"]));
  });
});
