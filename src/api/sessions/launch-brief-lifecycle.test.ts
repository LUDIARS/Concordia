import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { makeTestApp } from "../../../tests/helpers/test-app.js";
import { LAUNCH_BRIEF_RESEND_HEADER } from "../../control/launch-brief/delivery-policy.js";
import { _resetPendingRelictor, recordPendingRelictor } from "../../control/pending-relictor.js";
import { SESSION_WORK_POLICY_SOURCE } from "../../control/session-work-policy.js";
import { eventBus } from "../../events.js";
import { wsReceivers } from "../ws-receivers.js";

const BRIEF = "【リポ担当】あなたは親セッション parent から実装を任された担当です。\n\n## 依頼文 (親が記述)\nA を直す";
const BRIEF_SOURCE = "auto:repo-agent-brief";

let injects: Array<{ target: string; source: string | null; text: string }> = [];
let unsubscribe: () => void = () => undefined;

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setTimeout", "clearTimeout", "setInterval", "clearInterval", "Date"] });
  _resetPendingRelictor();
  wsReceivers.clear();
  injects = [];
  unsubscribe = eventBus.subscribe((event) => {
    if (event.type === "session.inject") {
      injects.push({ target: event.target_session_id, source: event.source, text: event.text });
    }
  });
});

afterEach(() => {
  unsubscribe();
  wsReceivers.clear();
  vi.useRealTimers();
});

async function startRepoAgent(childId: string) {
  const env = await makeTestApp();
  const post = async (path: string, body: unknown) => {
    const response = await env.app.request(path, {
      method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body),
    });
    expect(response.status).toBeLessThan(300);
  };
  await post("/v1/sessions", { id: "parent", provider: "claude-code", repo_path: "/workspace/Castra", host: "h" });
  recordPendingRelictor({
    cwd: "/workspace/Concordia/.wt-x", spawnId: `spawn-${childId}`, handoff: BRIEF, kind: "repo-agent",
    repoAgent: { parentSessionId: "parent", checkout: "/workspace/Concordia/.wt-x", projectCode: "Cc" },
  });
  await post("/v1/sessions", {
    id: childId, provider: "claude-code", repo_path: "/workspace/Concordia/.wt-x", host: "h",
    metadata: { concordia_spawn_id: `spawn-${childId}`, wrapped_by: "lictor" },
  });
  const toChild = () => injects.filter((item) => item.target === childId);
  const noticesToParent = () => injects.filter((item) => item.target === "parent" && item.source === "auto:launch-brief-notice");
  return { env, post, toChild, noticesToParent };
}

describe("起動時の依頼文 (登録から配送の監視まで)", () => {
  it("接続が遅れても案内と依頼文を失わず、 user 発言が無ければ親へ知らせて再送する", async () => {
    const h = await startRepoAgent("late-child");
    await vi.advanceTimersByTimeAsync(9_000);
    expect(h.toChild()).toEqual([]);

    wsReceivers.opened("late-child");
    await vi.advanceTimersByTimeAsync(1_000);
    expect(h.toChild().map((item) => item.source).slice(0, 1)).toEqual([SESSION_WORK_POLICY_SOURCE]);
    expect(h.toChild().at(-1)).toMatchObject({ source: BRIEF_SOURCE, text: BRIEF });

    await vi.advanceTimersByTimeAsync(190_000);
    expect(h.noticesToParent()).toHaveLength(1);
    expect(h.toChild().filter((item) => item.text === `${LAUNCH_BRIEF_RESEND_HEADER}${BRIEF}`)).toHaveLength(1);
    expect((await h.env.chat.list({ sessionId: "late-child", limit: 50 })).some((message) =>
      message.text.includes("届いていません"))).toBe(true);
  });

  it("依頼文の user 発言があれば再送しない", async () => {
    const h = await startRepoAgent("ok-child");
    wsReceivers.opened("ok-child");
    await vi.advanceTimersByTimeAsync(2_000);
    await h.post("/v1/sessions/ok-child/transcript-frame", { seq: 1, kind: "text", payload: { role: "user", text: BRIEF } });
    await vi.advanceTimersByTimeAsync(400_000);
    expect(h.noticesToParent()).toEqual([]);
    expect(h.toChild().filter((item) => item.source === BRIEF_SOURCE)).toHaveLength(1);
  });

  it("Lictor が依頼文の破棄を知らせたら、 期限を待たずに再送する", async () => {
    const h = await startRepoAgent("dropped-child");
    wsReceivers.opened("dropped-child");
    await vi.advanceTimersByTimeAsync(2_000);
    await h.post("/v1/sessions/dropped-child/event", {
      kind: "lictor.inject.dropped",
      payload: { stage: "pre_attach", reason: "hold_expired", event_type: "session.inject", source: BRIEF_SOURCE },
    });
    await vi.advanceTimersByTimeAsync(20_000);
    expect(h.noticesToParent()).toHaveLength(1);
    expect(h.toChild().filter((item) => item.source === BRIEF_SOURCE)).toHaveLength(2);
  });
});
