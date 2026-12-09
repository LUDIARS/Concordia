import { describe, it, expect, beforeEach } from "vitest";
import { makeTestApp, TEST_ADMIN_HEADERS } from "./helpers/test-app.js";

async function buildTestApp() {
  return await makeTestApp();
}

describe("sessions API — pending-question / discord-channels", () => {
  let env: Awaited<ReturnType<typeof buildTestApp>>;
  beforeEach(async () => { env = await buildTestApp(); });

  describe("pending-question / answer-question", () => {
    it("閉鎖済み質問は回答形式にかかわらず 409、未閉鎖の不正入力は 400", async () => {
      const created = await env.app.request("/v1/sessions", {
        method: "POST", headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "closed-q", provider: "claude-code", repo_path: "/x", host: "h" }),
      });
      expect(created.status).toBe(200);
      const question = await env.pendingQuestions.insert({ session_id: "closed-q", question: "Choose", options: ["A"] });
      const send = (answer: Record<string, unknown>) => env.app.request("/v1/sessions/closed-q/answer-question", {
        method: "POST", headers: { "content-type": "application/json" },
        body: JSON.stringify({ question_id: question.id, ...answer }),
      });
      expect((await send({})).status).toBe(400);
      env.db.prepare("UPDATE discord_pending_questions SET closed_at = ?, close_reason = ? WHERE id = ?")
        .run(123, "session_inactive", question.id);
      for (const answer of [{}, { answer_index: 0 }, { answer_index: -1 }]) {
        const response = await send(answer);
        expect(response.status).toBe(409);
        expect(await response.json()).toEqual({ error: "question_closed" });
      }
      expect(await env.pendingQuestions.findById(question.id)).toMatchObject({ closed_at: 123, answered_at: null, answer_text: null });
    });

    it("POST /v1/sessions は goal inject ではなく collaboration context packet を返す", async () => {
      const r = await env.app.request("/v1/sessions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "iw", provider: "claude-code", repo_path: "/work/Concordia", branch: "main", host: "h" }),
      });
      expect(r.status).toBe(200);
      const j = await r.json() as any;
      // 旧 initial_work picker と goal-start inject は廃止。協働 context だけ返す。
      expect(j.initial_work).toBeUndefined();
      expect(j.goal).toEqual({ mode: "complete" });
      expect(j.context_packet.repo.project).toBe("Concordia");
      expect(j.context_packet.stalled_recovery.inject_source).toBe("auto:stall-nudge");
      const detail = await (await env.app.request("/v1/sessions/iw")).json() as any;
      expect(detail.events.some((e: any) => e.kind === "inject" && e.payload?.source === "auto:goal-start")).toBe(false);
    });

    it("POST/GET /goal でゴールを変更・取得できる (metadata に保存)", async () => {
      await env.app.request("/v1/sessions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "g1", provider: "claude-code", repo_path: "/work/Concordia", branch: "main", host: "h" }),
      });
      const set = await env.app.request("/v1/sessions/g1/goal", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ mode: "scoped", text: "月内目標 #441" }),
      });
      expect(set.status).toBe(200);
      expect((await set.json() as any).goal).toEqual({ mode: "scoped", text: "月内目標 #441" });
      const got = await (await env.app.request("/v1/sessions/g1/goal")).json() as any;
      expect(got.goal).toEqual({ mode: "scoped", text: "月内目標 #441" });
      const detail = await (await env.app.request("/v1/sessions/g1")).json() as any;
      expect(detail.session.metadata.goal).toEqual({ mode: "scoped", text: "月内目標 #441" });
    });

    it("POST pending-question stores row + emits question.posted", async () => {
      await env.app.request("/v1/sessions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "pq", provider: "claude-code", repo_path: "/x", host: "h" }),
      });
      const { eventBus } = await import("../src/events.js");
      const hits: any[] = [];
      const unsub = eventBus.subscribe((ev) => { if (ev.type === "question.posted") hits.push(ev); });
      try {
        const r = await env.app.request("/v1/sessions/pq/pending-question", {
          method: "POST",
          headers: { "content-type": "application/json" },
          body: JSON.stringify({ question: "Pick one", options: ["A", "B"] }),
        });
        expect(r.status).toBe(200);
        const j = await r.json() as any;
        expect(j.ok).toBe(true);
        expect(j.question_id).toBeGreaterThan(0);
        expect(hits).toHaveLength(1);
      } finally {
        unsub();
      }
    });

    it("POST answer-question answers once and second try is 409", async () => {
      await env.app.request("/v1/sessions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "aq", provider: "claude-code", repo_path: "/x", host: "h" }),
      });
      const qRes = await env.app.request("/v1/sessions/aq/pending-question", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ question: "Pick one", options: ["A", "B"] }),
      });
      const q = await qRes.json() as any;
      const r1 = await env.app.request("/v1/sessions/aq/answer-question", {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
        body: JSON.stringify({ question_id: q.question_id, answer_index: 1 }),
      });
      expect(r1.status).toBe(200);
      const j1 = await r1.json() as any;
      expect(j1.answer_text).toBe("B");

      const r2 = await env.app.request("/v1/sessions/aq/answer-question", {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
        body: JSON.stringify({ question_id: q.question_id, answer_index: 0 }),
      });
      expect(r2.status).toBe(409);
    });
  });

  describe("GET /v1/sessions/:id/discord-channels", () => {
    it("returns null session channel when none created, meta channels from config", async () => {
      const env2 = await makeTestApp();
      // discord_config に meta channel を仕込む
      await env2.discordConfig.set("chitchat_channel_id", "111");
      await env2.discordConfig.set("consultation_channel_id", "222");
      const localApp = env2.app;
      await localApp.request("/v1/sessions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "ds", provider: "claude-code", repo_path: "/x", host: "h" }),
      });
      const res = await localApp.request("/v1/sessions/ds/discord-channels");
      expect(res.status).toBe(200);
      const j = await res.json() as any;
      expect(j.ok).toBe(true);
      expect(j.session_channel_id).toBe(null); // channel 未作成
      expect(j.meta_channels.chitchat).toBe("111");
      expect(j.meta_channels.consultation).toBe("222");
      expect(j.meta_channels.system).toBe(null);
    });

    it("returns the session channel id once a row exists", async () => {
      const env2 = await makeTestApp();
      const channels = env2.discordChannels;
      const localApp = env2.app;
      await localApp.request("/v1/sessions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ id: "ds2", provider: "claude-code", repo_path: "/x", host: "h" }),
      });
      channels.upsert({ session_id: "ds2", channel_id: "999", status: "active" });
      const res = await localApp.request("/v1/sessions/ds2/discord-channels");
      const j = await res.json() as any;
      expect(j.session_channel_id).toBe("999");
      expect(j.session_channel_status).toBe("active");
    });

    it("404 for unknown session", async () => {
      const res = await env.app.request("/v1/sessions/nope/discord-channels");
      expect(res.status).toBe(404);
    });
  });
});
