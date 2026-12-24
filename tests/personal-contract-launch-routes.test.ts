/**
 * 個人契約での起動・入力の受け口 (spec/feature/personal-contract-auto-stop.md) の結合確認。
 *
 * - `/v1/admin/spawn-session`: ルートは自分で self を付けない。管理トークン (WebUI) か、持ち主と引き直せた
 *   行為者だけが self。行為者の無い要求は self-automation、持ち主でない行為者と連合の起動は other で、断る。
 * - `/:id/fork`: 管理トークンが一致したときだけ通す。
 * - `/:id/inject` の `web-ui` 出所: 管理トークンが一致したときだけ名乗れる。持ち主の発言 (`discord:`/`slack:`) と
 *   プロセス内の出所は内部トークン (Bot の adapter) が要り、Enter キーの出所は本文が Enter キーのときだけ。
 * - 行為者 (押した人の ID) は内部トークンを付けた要求からだけ受ける。
 */
import { beforeEach, describe, expect, it } from "vitest";
import type { SpawnRequest } from "../src/control/spawner.js";
import { FEDERATION_LAUNCH_VIA } from "../src/personal-contract/launch-actor.js";
import { ENTER_KEY_TEXT } from "../src/platform/enter-key.js";
import { makeTestApp, TEST_ADMIN_HEADERS, TEST_INTERNAL_HEADERS, TEST_REMOTE_CALLER_HEADERS, TEST_TENDENTIA_CALLER_TOKEN } from "./helpers/test-app.js";

const OWNER = "111111111111";
const STRANGER = "222222222222";

describe("personal contract launch routes", () => {
  let env: Awaited<ReturnType<typeof makeTestApp>>;
  let spawnCalls: SpawnRequest[];

  beforeEach(async () => {
    spawnCalls = [];
    env = await makeTestApp({
      inputAuthority: (platform, userId) => (platform === "discord" && userId === OWNER ? "owner" : "other"),
      sessionSpawn: (request) => {
        spawnCalls.push(request);
        return { ok: true, pid: 1, command: ["wt.exe"] };
      },
    });
    await env.adminState.setWorkspaceRoot(env.logsDir);
  }, 30_000);

  const spawn = (body: Record<string, unknown>, headers: Record<string, string> = {}) =>
    Promise.resolve(env.app.request("/v1/admin/spawn-session", {
      method: "POST",
      headers: { "content-type": "application/json", ...headers },
      body: JSON.stringify(body),
    }));

  it("Tendentia のトークンは委託の口にだけ配線され、セッションの起動・管理の操作・ほかの委託には効かない", async () => {
    const headers = { "content-type": "application/json", "x-concordia-tendentia-caller": TEST_TENDENTIA_CALLER_TOKEN };
    const post = (path: string, body: unknown, method = "POST") => env.app.request(path, { method, headers, body: JSON.stringify(body) });
    const other = await post("/v1/delegation/invoke", { call_name: "sol", args: {}, spawn: true });
    expect([other.status, ((await other.json()) as { error: string }).error]).toEqual([403, "tendentia_call_not_allowed"]);
    const known = await post("/v1/delegation/invoke", { call_name: "grok-trend-daily", args: {}, spawn: true });
    expect([known.status, ((await known.json()) as { error: string }).error]).toEqual([400, "tendentia_request_key_required"]);
    expect((await spawn({ provider: "claude", cwd: env.logsDir }, headers)).status).toBeGreaterThanOrEqual(400);
    expect((await post("/v1/admin/settings", {}, "PUT")).status).toBeGreaterThanOrEqual(400);
    expect(spawnCalls).toHaveLength(0);
  });

  describe("POST /v1/admin/spawn-session", () => {
    it("管理トークンが一致した WebUI の起動は self で通す", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir }, TEST_ADMIN_HEADERS);
      expect(res.status).toBe(200);
      expect(spawnCalls.map((call) => call.origin)).toEqual(["self"]);
    });

    it("行為者もトークンも無い起動は self-automation として断る (WebUI がトークンを求め直せる 401)", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir });
      expect(res.status).toBe(401);
      expect(((await res.json()) as { error: string }).error).toBe("admin_token_required");
      expect(spawnCalls).toHaveLength(0);
    });

    it("トークンが違えば 403 で断る", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir }, { "x-concordia-admin-token": "wrong" });
      expect(res.status).toBe(403);
      expect(spawnCalls).toHaveLength(0);
    });

    it("持ち主と引き直せた行為者は self、持ち主でない行為者は other として断る", async () => {
      expect((await spawn({ provider: "claude", cwd: env.logsDir, requester_discord_user_id: OWNER }, TEST_INTERNAL_HEADERS)).status).toBe(200);
      expect(spawnCalls.map((call) => call.origin)).toEqual(["self"]);
      const refused = await spawn({ provider: "claude", cwd: env.logsDir, requester_discord_user_id: STRANGER }, TEST_INTERNAL_HEADERS);
      expect(refused.status).toBe(403);
      expect(((await refused.json()) as { error: string }).error).toMatch(/personal_contract/);
      expect(spawnCalls).toHaveLength(1);
    });

    it("内部トークンの無い要求の行為者は受けない (持ち主の ID を名乗っても起動しない)", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir, requester_discord_user_id: OWNER });
      expect(res.status).toBe(403);
      expect(((await res.json()) as { error: string }).error).toBe("internal_actor_token_required");
      const wrong = await spawn(
        { provider: "claude", cwd: env.logsDir, requester_discord_user_id: OWNER },
        { "x-concordia-internal-token": "wrong" },
      );
      expect(wrong.status).toBe(403);
      expect(spawnCalls).toHaveLength(0);
    });

    it("内部トークンが設定されていない構成では行為者を受けない (fail-closed)", async () => {
      const closed = await makeTestApp({
        internalActorToken: null,
        inputAuthority: (platform, userId) => (platform === "discord" && userId === OWNER ? "owner" : "other"),
        sessionSpawn: (request) => { spawnCalls.push(request); return { ok: true, pid: 1, command: ["wt.exe"] }; },
      });
      await closed.adminState.setWorkspaceRoot(closed.logsDir);
      const res = await closed.app.request("/v1/admin/spawn-session", {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_INTERNAL_HEADERS },
        body: JSON.stringify({ provider: "claude", cwd: closed.logsDir, requester_discord_user_id: OWNER }),
      });
      expect(res.status).toBe(403);
      expect(spawnCalls).toHaveLength(0);
    });

    it("連合の拠点の起動は、トークンや持ち主の行為者があっても other として断る", async () => {
      const res = await spawn(
        { provider: "claude", cwd: env.logsDir, launch_via: FEDERATION_LAUNCH_VIA, requester_discord_user_id: OWNER },
        { ...TEST_ADMIN_HEADERS, ...TEST_INTERNAL_HEADERS },
      );
      expect(res.status).toBe(403);
      expect(spawnCalls).toHaveLength(0);
    });

    it("受け入れ条件 4・5: body や header に本人の券 ID を書いても HTTP からは self にならず、券も作られない", async () => {
      const forged = await spawn(
        {
          provider: "claude",
          cwd: env.logsDir,
          owner_ticket_id: "ot_550e8400-e29b-41d4-a716-446655440000",
          ownerTicketId: "ot_550e8400-e29b-41d4-a716-446655440000",
          issued_via: "web-instruction",
          proposal_id: "prop-forged",
          request_id: "req-forged",
        },
        { "x-concordia-owner-ticket": "ot_550e8400-e29b-41d4-a716-446655440000" },
      );
      expect(forged.status).toBe(401);
      expect(spawnCalls).toHaveLength(0);
      expect(await env.ownerTickets.list()).toEqual([]);

      // 管理トークン付きで /v1/admin/spawn-session を呼んでも body の内容から券は作られない
      const adminRes = await spawn(
        {
          provider: "claude",
          cwd: env.logsDir,
          owner_ticket_id: "ot_550e8400-e29b-41d4-a716-446655440000",
          issued_via: "web-instruction",
          proposal_id: "prop-not-created",
          request_id: "req-not-created",
        },
        TEST_ADMIN_HEADERS,
      );
      expect(adminRes.status).toBe(200);
      expect(await env.ownerTickets.list()).toEqual([]);
    });
  });

  describe("POST /v1/admin/spawn-session: 本人のリモート MCP (Duet) からの起動", () => {
    it("リモート呼び出し元トークンが一致すれば self で通す", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir }, TEST_REMOTE_CALLER_HEADERS);
      expect(res.status).toBe(200);
      expect(spawnCalls.map((call) => call.origin)).toEqual(["self"]);
    });

    it("トークンが違えば起動しない", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir }, { "x-concordia-remote-caller": "wrong-remote-caller-token-0123456789" });
      expect(res.status).toBe(401);
      expect(spawnCalls).toHaveLength(0);
    });

    it("連合の印があれば、トークンが一致しても other として断る", async () => {
      const res = await spawn({ provider: "claude", cwd: env.logsDir, launch_via: FEDERATION_LAUNCH_VIA }, TEST_REMOTE_CALLER_HEADERS);
      expect(res.status).toBe(403);
      expect(spawnCalls).toHaveLength(0);
    });

    it("起動以外の口 (fork) ではトークンを受けない", async () => {
      await env.repo.insertSession({
        id: "parent-remote", provider: "claude-code", repo_path: env.logsDir, repo_origin: null, branch: null, host: "h",
        started_at: Math.floor(Date.now() / 1000), last_seen_at: Math.floor(Date.now() / 1000), transcript_path: null,
        metadata: null,
      });
      const res = await env.app.request("/v1/sessions/parent-remote/fork", {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_REMOTE_CALLER_HEADERS },
        body: JSON.stringify({ claude_uuid: "uuid-remote" }),
      });
      expect(res.status).toBe(401);
      expect(spawnCalls).toHaveLength(0);
    });

    it("Cc にトークンが設定されていなければ受けない (fail-closed)", async () => {
      const closed = await makeTestApp({
        remoteCallerToken: null,
        sessionSpawn: (request) => {
          spawnCalls.push(request);
          return { ok: true, pid: 1, command: ["wt.exe"] };
        },
      });
      await closed.adminState.setWorkspaceRoot(closed.logsDir);
      const res = await closed.app.request("/v1/admin/spawn-session", {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_REMOTE_CALLER_HEADERS },
        body: JSON.stringify({ provider: "claude", cwd: closed.logsDir }),
      });
      expect(res.status).toBe(401);
      expect(spawnCalls).toHaveLength(0);
    }, 30_000);
  });

  describe("POST /v1/admin/spawn-session の判定の順", () => {
    it("断る要求では依頼者の既定値・事前ヒアリングを書かない (判定は部署を解決した直後)", async () => {
      const subsidiaryId = (await env.subsidiary.create({ name: "sub", platform: "discord" })).id;
      const work = await env.useCases.create({
        name: "改修", slug: "fix-with-intake", format: "chores", summary: "", work_mode: "edit", pre_data: "",
        use_requester_profile: false, intake_enabled: true,
      });
      const dept = await env.departmentService.create({ subsidiary_id: subsidiaryId, name: "改修課", slug: "fixing", settings: {}, use_case_id: work.id });
      if (!dept.ok) throw new Error("department setup failed");
      const body = {
        department: dept.department.id, subsidiary_id: subsidiaryId, provider: "claude", prompt: "Q",
        requester_discord_user_id: STRANGER,
        consultation_intake: { topic: "設計", skill_level: "中級", role_title: "エンジニア", purpose: "", source: "modal" },
      };
      expect((await spawn(body, TEST_INTERNAL_HEADERS)).status).toBe(403);
      expect(await env.requesterProfiles.list(subsidiaryId)).toEqual([]);
      // 持ち主の操作 (管理トークン) なら同じ依頼で起動し、依頼者の既定値を記録する (上の空が判定の順のおかげだと確かめる)。
      expect((await spawn(body, { ...TEST_INTERNAL_HEADERS, ...TEST_ADMIN_HEADERS })).status).toBe(200);
      expect(await env.requesterProfiles.list(subsidiaryId)).not.toEqual([]);
    });
  });

  describe("POST /v1/sessions/:id/fork", () => {
    beforeEach(async () => {
      await env.repo.insertSession({
        id: "parent", provider: "claude-code", repo_path: env.logsDir, repo_origin: null, branch: null, host: "h",
        started_at: Math.floor(Date.now() / 1000), last_seen_at: Math.floor(Date.now() / 1000), transcript_path: null,
        metadata: null,
      });
    });

    it("管理トークンの無い fork は断り、起動しない", async () => {
      const res = await env.app.request("/v1/sessions/parent/fork", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ claude_uuid: "uuid-1" }),
      });
      expect(res.status).toBe(401);
      expect(spawnCalls).toHaveLength(0);
    });
  });

  describe("POST /v1/sessions/:id/inject (source web-ui)", () => {
    beforeEach(async () => {
      await env.repo.insertSession({
        id: "target", provider: "claude-code", repo_path: env.logsDir, repo_origin: null, branch: null, host: "h",
        started_at: Math.floor(Date.now() / 1000), last_seen_at: Math.floor(Date.now() / 1000), transcript_path: null,
        metadata: null,
      });
    });

    it("web-ui は管理トークンが無ければ名乗れない", async () => {
      const missing = await env.app.request("/v1/sessions/target/inject", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ text: "hello", source: "web-ui" }),
      });
      expect(missing.status).toBe(401);
      const mismatch = await env.app.request("/v1/sessions/target/inject", {
        method: "POST",
        headers: { "content-type": "application/json", "x-concordia-admin-token": "wrong" },
        body: JSON.stringify({ text: "hello", source: "web-ui" }),
      });
      expect(mismatch.status).toBe(403);
    });

    const inject = (body: Record<string, unknown>, headers: Record<string, string> = {}) =>
      Promise.resolve(env.app.request("/v1/sessions/target/inject", {
        method: "POST",
        headers: { "content-type": "application/json", ...headers },
        body: JSON.stringify(body),
      }));

    it("持ち主の発言の出所 (discord:/slack:) は内部トークンが無ければ名乗れない", async () => {
      for (const source of [`discord:${OWNER}:chan:msg`, "slack:U0OWNER:C1"]) {
        const res = await inject({ text: "hello", source });
        expect(res.status).toBe(403);
        expect(((await res.json()) as { error: string }).error).toBe("internal_actor_token_required");
        expect([401, 403]).not.toContain((await inject({ text: "hello", source }, TEST_INTERNAL_HEADERS)).status);
      }
    });

    it("プロセス内だけの出所は HTTP から名乗れない (内部トークンを付けた chat-worker の取り次ぎを除く)", async () => {
      for (const source of [
        "cc-session-work-policy", "cc-project-rules", "delegation-prompt", "auto:launch-brief", "auto:session-end",
        "auto:handover-handoff", "auto:goal-and-go", "handover-handoff-request", "handover-handoff-request-enter",
      ]) {
        const res = await inject({ text: "hello", source });
        expect(res.status).toBe(403);
        expect(((await res.json()) as { error: string }).error).toBe("process_only_inject_source");
      }
    });

    it("Enter キーの出所は、内部トークンを付けた要求で、本文が Enter キーそのもののときだけ受ける", async () => {
      const res = await inject({ text: "rm -rf", source: "discord-enter" }, TEST_INTERNAL_HEADERS);
      expect(res.status).toBe(400);
      expect(((await res.json()) as { error: string }).error).toBe("enter_source_requires_enter_key");
      const unsigned = await inject({ text: ENTER_KEY_TEXT, source: "discord-enter" });
      expect(unsigned.status).toBe(403);
      expect(((await unsigned.json()) as { error: string }).error).toBe("internal_actor_token_required");
      expect([400, 401, 403]).not.toContain((await inject({ text: ENTER_KEY_TEXT, source: "discord-enter" }, TEST_INTERNAL_HEADERS)).status);
    });

    it("管理トークンが一致すれば受け口を通る", async () => {
      const res = await env.app.request("/v1/sessions/target/inject", {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
        body: JSON.stringify({ text: "hello", source: "web-ui" }),
      });
      expect([401, 403]).not.toContain(res.status);
    });
  });

  describe("許可応答と回答の受け口の行為者 (qa-actor)", () => {
    const createSession = async (id: string) => {
      await env.app.request("/v1/sessions", {
        method: "POST", headers: { "content-type": "application/json" },
        body: JSON.stringify({ id, provider: "claude-code", repo_path: "/x", host: "h" }),
      });
    };
    const postQuestion = async (id: string) => (await (await env.app.request(`/v1/sessions/${id}/pending-question`, {
      method: "POST", headers: { "content-type": "application/json" },
      body: JSON.stringify({ question: "Pick", options: ["A", "B"] }),
    })).json() as { question_id: number }).question_id;
    const answer = (id: string, body: Record<string, unknown>, headers: Record<string, string>) => env.app.request(`/v1/sessions/${id}/answer-question`, {
      method: "POST", headers: { "content-type": "application/json", ...headers }, body: JSON.stringify(body),
    });

    it("回答は WebUI (管理トークン) か、内部トークン付きで持ち主が押した Bot の要求だけを受ける", async () => {
      const { eventBus } = await import("../src/events.js");
      const answered: Array<{ answerer?: unknown }> = [];
      const unsubscribe = eventBus.subscribe((event) => {
        if (event.type === "question.answered") answered.push({ answerer: (event as { answerer?: unknown }).answerer });
      });
      try {
        await createSession("aq-1");
        const q1 = await postQuestion("aq-1");
        const owner = { platform: "discord", user_id: OWNER };
        expect((await answer("aq-1", { question_id: q1, answer_index: 0, answerer: owner }, {})).status).toBe(401);
        expect((await answer("aq-1", { question_id: q1, answer_index: 0 }, { "x-concordia-admin-token": "wrong" })).status).toBe(403);
        expect((await answer("aq-1", { question_id: q1, answer_index: 0, answerer: owner }, { "x-concordia-internal-token": "wrong" })).status).toBe(403);
        const stranger = await answer("aq-1", { question_id: q1, answer_index: 0, answerer: { platform: "discord", user_id: STRANGER } }, TEST_INTERNAL_HEADERS);
        expect(stranger.status).toBe(403);
        expect(await stranger.json()).toEqual({ error: "personal_contract_actor_not_owner" });
        const anonymous = await answer("aq-1", { question_id: q1, answer_index: 0 }, TEST_INTERNAL_HEADERS);
        expect(await anonymous.json()).toEqual({ error: "personal_contract_actor_required" });
        expect((await answer("aq-1", { question_id: q1, answer_index: 0, answerer: owner }, TEST_INTERNAL_HEADERS)).status).toBe(200);

        // WebUI は管理トークンで受ける。名乗った回答者は内部トークンが無いので捨てる。
        await createSession("aq-2");
        const q2 = await postQuestion("aq-2");
        expect((await answer("aq-2", { question_id: q2, answer_index: 0, answerer: owner }, TEST_ADMIN_HEADERS)).status).toBe(200);
      } finally {
        unsubscribe();
      }
      expect(answered).toEqual([{ answerer: { platform: "discord", user_id: OWNER } }, { answerer: undefined }]);
    });

    it("許可応答も同じ。断った要求は Lictor へ渡さない", async () => {
      await createSession("pr-1");
      const respond = (body: Record<string, unknown>, headers: Record<string, string>) => env.app.request("/v1/sessions/pr-1/permission-response", {
        method: "POST", headers: { "content-type": "application/json", ...headers },
        body: JSON.stringify({ request_id: "r1", decision: "allow", ...body }),
      });
      expect((await respond({}, {})).status).toBe(401);
      expect((await respond({ actor: { platform: "discord", user_id: STRANGER } }, TEST_INTERNAL_HEADERS)).status).toBe(403);
      expect((await respond({}, TEST_INTERNAL_HEADERS)).status).toBe(403);
      // 関所を通った要求は Lictor の宛先の解決へ進む (テストには Lictor が無いので 404)。
      expect((await respond({ actor: { platform: "discord", user_id: OWNER } }, TEST_INTERNAL_HEADERS)).status).toBe(404);
      expect((await respond({}, TEST_ADMIN_HEADERS)).status).toBe(404);
      expect((await env.app.request("/v1/sessions/missing/permission-response", {
        method: "POST", headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
        body: JSON.stringify({ request_id: "r1", decision: "allow" }),
      })).status).toBe(404);
    });
  });
});
