import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SessionMessagesRepo } from "../db/session-messages-repo.js";
import { SessionMessageService } from "./service.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { emitAutoSessionEndInject } from "../control/auto-session-end-inject.js";
import type { SessionRow } from "../shared/types.js";

let db: ReturnType<typeof makeTestDb>;
let repo: SessionMessagesRepo;
let listener: ((ev: ConcordiaEvent) => unknown) | null;
let emitted: ConcordiaEvent[];
let service: SessionMessageService;

beforeEach(() => {
  db = makeTestDb();
  repo = new SessionMessagesRepo(testDbPort(db));
  listener = null;
  emitted = [];
  service = new SessionMessageService({
    repo,
    subscribe: (l) => {
      listener = l;
      return () => { listener = null; };
    },
    emit: (ev) => { emitted.push(ev); },
  });
  service.start();
});

/** 購読へ event を渡し、 その投影が終わるまで待つ。 */
async function dispatch(ev: ConcordiaEvent): Promise<void> {
  await listener?.(ev);
}

describe("SessionMessageService", () => {
  it("does not hide a same-text transcript following an injection without delivery identity", async () => {
    await dispatch({ type: "session.inject", target_session_id: "s1", text: "same", source: "discord:u", ts: 100 });
    const frame: ConcordiaEvent = { type: "transcript.frame", target_session_id: "s1", seq: 1,
      kind: "text", payload: { role: "user", text: "same" }, ts: 101 };
    await dispatch(frame);
    await dispatch(frame);
    const rows = await repo.list("s1");
    expect(rows).toHaveLength(2);
    expect(rows.every(row => row.metadata?.echo_of_message_id === undefined)).toBe(true);
    await new SessionMessageService({ repo, emit: () => {} }).project(frame);
    expect(await repo.list("s1")).toHaveLength(2);
  });
  it("keeps raw termination delivery observable without canonical rows or UI notifications",async ()=>{
    const observed:ConcordiaEvent[]=[];
    const unsubscribe=eventBus.subscribe(ev=>observed.push(ev));
    const stop=new SessionMessageService({repo}).start();
    try {
      const session:SessionRow={id:"s1",provider:"codex-cli",status:"active",repo_path:"/test",
        repo_origin:null,branch:null,host:"test",started_at:111,ended_at:null,last_seen_at:111,
        current_task:null,transcript_path:null,metadata:null,ws_clients:1,target_project:null};
      expect(emitAutoSessionEndInject(session)).toBe(true);
      expect(observed).toContainEqual(expect.objectContaining({type:"session.inject",source:"auto:session-end",text:"$session-end"}));
      expect(await repo.list("s1")).toHaveLength(0);
      expect(observed.some(ev=>ev.type==="session.message" || ev.type==="session.message.summary")).toBe(false);
      eventBus.emit({type:"session.inject",target_session_id:"s1",source:"web:human",text:"$session-end",ts:111});
      // 投影は購読の待ち行列で非同期に進む。
      await expect.poll(() => repo.list("s1")).toHaveLength(1);
      expect((await repo.list("s1"))[0].content).toBe("$session-end");
      expect(observed.some(ev=>ev.type==="session.message")).toBe(true);
    } finally {stop();unsubscribe();}
  });
  it("persists a projected message and emits session.message with op=create", async () => {
    await dispatch({ type: "transcript.frame", target_session_id: "s1", seq: 1, kind: "text", payload: { role: "user", text: "hi" }, ts: 111 });

    const rows = await repo.list("s1");
    expect(rows).toHaveLength(1);
    expect(rows[0].content).toBe("hi");
    expect(rows[0].ts).toBe(111);

    const messageEvents = emitted.filter((e) => e.type === "session.message");
    expect(messageEvents).toHaveLength(1);
    expect(messageEvents[0]).toMatchObject({ type: "session.message", target_session_id: "s1", op: "create" });
    expect(messageEvents[0]).toMatchObject({ message: { dedupe_key: "frame:1" } });

    const summaryEvents = emitted.filter((e) => e.type === "session.message.summary");
    expect(summaryEvents).toHaveLength(1);
  });

  it("drops thinking frames by default, and projects them only when enabled", async () => {
    const thinking: ConcordiaEvent = {
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 1,
      kind: "thinking",
      payload: { text: "private reasoning" },
      ts: 111,
    };
    await dispatch(thinking);
    expect(await repo.list("s1")).toHaveLength(0);

    const enabled = new SessionMessageService({
      repo,
      isThinkingEnabled: () => true,
      subscribe: (next) => {
        listener = next;
        return () => { listener = null; };
      },
      emit: (ev) => emitted.push(ev),
    });
    enabled.start();
    await dispatch(thinking);
    expect(await repo.list("s1")).toHaveLength(1);
  });

  it("routes Task create + tool-result completion to the same row via op=update", async () => {
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 1,
      kind: "tool-use",
      payload: { name: "Task", tool_use_id: "tu-1", task: { subagent_type: "Explore", description: "find" } },
      ts: 100,
    });
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 2,
      kind: "tool-result",
      payload: { tool_use_id: "tu-1", is_error: false, preview: "found it" },
      ts: 200,
    });

    const rows = await repo.list("s1");
    expect(rows).toHaveLength(1);
    expect(rows[0].content).toBe("found it");
    expect(rows[0].edited_ts).toBe(200);
    expect(rows[0].author_label).toBe("Explore");

    const ops = emitted.filter((e) => e.type === "session.message").map((e) => (e as { op: string }).op);
    expect(ops).toEqual(["create", "update"]);
  });

  it("updates a normal tool message with only its outcome", async () => {
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 1,
      kind: "tool-use",
      payload: { name: "Bash", tool_use_id: "tu-1", input_preview: '{"command":"secret output"}' },
      ts: 100,
    });
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 2,
      kind: "tool-result",
      payload: { tool_use_id: "tu-1", is_error: false, preview: "secret result" },
      ts: 200,
    });

    const rows = await repo.list("s1");
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({ author_label: "Bash", content: "成功", edited_ts: 200 });
    expect(rows[0].metadata).toEqual({ tool_use_id: "tu-1", is_error: false, failure: null });
  });

  it("clears stale failure detail when a tool result is replayed without detail", async () => {
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 1,
      kind: "tool-use",
      payload: { name: "Bash", tool_use_id: "tu-replay", input_preview: '{"command":"npm test"}' },
      ts: 100,
    });
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 2,
      kind: "tool-result",
      payload: { tool_use_id: "tu-replay", is_error: true, preview: "first error" },
      ts: 200,
    });
    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 3,
      kind: "tool-result",
      payload: { tool_use_id: "tu-replay", is_error: false, preview: "ok" },
      ts: 300,
    });

    expect((await repo.list("s1"))[0].metadata).toEqual({
      tool_use_id: "tu-replay",
      is_error: false,
      failure: null,
    });
  });

  it("preserves the question prompt, options, platform, and metadata across state updates", async () => {
    await dispatch({
      type: "question.posted",
      target_session_id: "s1",
      question_id: 7,
      question: "どちらにしますか？",
      options: ["A", "B"],
      requester_platform: "discord",
      requester_user_id: "private-user-id",
      ts: 100,
    });
    await dispatch({
      type: "question.answered",
      target_session_id: "s1",
      question_id: 7,
      answer_index: 1,
      answer_text: "B",
      ts: 200,
    });
    await dispatch({
      type: "question.resolved",
      target_session_id: "s1",
      question_id: 7,
      ts: 300,
    });

    const [row] = await repo.list("s1");
    expect(row.content).toBe("どちらにしますか？");
    expect(row.components?.[0]).toMatchObject({ kind: "question_options" });
    expect(row.author_platform).toBe("discord");
    expect(row.metadata).toMatchObject({
      question_id: 7,
      answer_index: 1,
      answer_text: "B",
      answered: true,
      resolved: true,
    });
    expect(row.metadata).not.toHaveProperty("requester_user_id");
  });

  it("returns a cleanup callback that removes its event subscription", () => {
    let activeListener: ((ev: ConcordiaEvent) => void) | null = null;
    const isolated = new SessionMessageService({
      repo,
      subscribe: (next) => {
        activeListener = next;
        return () => { activeListener = null; };
      },
    });

    const stop = isolated.start();
    expect(activeListener).not.toBeNull();
    stop();
    expect(activeListener).toBeNull();
  });

  it("ignores events with no resolvable session id", async () => {
    await dispatch({ type: "ping", ts: 1 });
    expect(emitted).toHaveLength(0);
  });

  it("does not collapse identical injected messages from the same second", async () => {
    const injection: ConcordiaEvent = {
      type: "session.inject",
      target_session_id: "s1",
      text: "repeat",
      source: "web",
      ts: 100,
    };
    await dispatch(injection);
    await dispatch(injection);
    expect((await repo.list("s1")).map((row) => row.content)).toEqual(["repeat", "repeat"]);
  });

  it("projects one session's events in arrival order even while earlier projections wait on the database", async () => {
    const inject = (text: string, ts: number): ConcordiaEvent => ({ type: "session.inject", target_session_id: "s1", text, source: "web", ts });
    // 待たずに続けて届ける (購読側は event ごとに待たない)。
    const pending = [dispatch(inject("first", 100)), dispatch(inject("second", 100)), dispatch(inject("third", 101))];
    await Promise.all(pending);
    expect((await repo.list("s1")).map((row) => row.content)).toEqual(["first", "second", "third"]);
  });

  it("keeps projecting a session after one projection fails", async () => {
    let fail = true;
    const flaky = new SessionMessageService({
      repo,
      isFinalOnly: () => {
        if (fail) { fail = false; throw new Error("policy lookup failed"); }
        return false;
      },
      emit: () => {},
    });
    await flaky.enqueue({ type: "session.ended", session_id: "s1", ts: 100 });
    await flaky.enqueue({ type: "session.inject", target_session_id: "s1", text: "after failure", source: "web", ts: 101 });
    expect((await repo.list("s1")).map((row) => row.content)).toContain("after failure");
  });

  it("restores normal tool tool_use_id → dedupe_key context from persisted rows for a session seen again", async () => {
    await repo.upsert({
      session_id: "s1",
      ts: 50,
      author_type: "tool",
      author_label: "Bash",
      content: "実行中",
      dedupe_key: "frame:9",
      metadata: { tool_use_id: "tu-9" },
    });

    // Fresh service instance simulates a process restart: context map starts empty
    // and must be hydrated from the repo on first touch of the session.
    const restarted = new SessionMessageService({
      repo,
      subscribe: (l) => { listener = l; return () => { listener = null; }; },
      emit: (ev) => emitted.push(ev),
    });
    restarted.start();
    emitted = [];

    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 10,
      kind: "tool-result",
      payload: { tool_use_id: "tu-9", is_error: false, preview: "done after restart" },
      ts: 300,
    });

    const rows = await repo.list("s1");
    expect(rows).toHaveLength(1);
    expect(rows[0].dedupe_key).toBe("frame:9");
    expect(rows[0].content).toBe("成功");
  });

  it("restores Task tool_use_id → dedupe_key context from persisted rows for a session seen again", async () => {
    await repo.upsert({
      session_id: "s1",
      ts: 50,
      author_type: "task",
      author_label: "Explore",
      content: "find the issue",
      dedupe_key: "task:tu-10",
      metadata: { tool_use_id: "tu-10" },
    });

    // Fresh service instance simulates a process restart: Task mappings must
    // remain available alongside normal tool mappings.
    const restarted = new SessionMessageService({
      repo,
      subscribe: (l) => { listener = l; return () => { listener = null; }; },
      emit: (ev) => emitted.push(ev),
    });
    restarted.start();
    emitted = [];

    await dispatch({
      type: "transcript.frame",
      target_session_id: "s1",
      seq: 11,
      kind: "tool-result",
      payload: { tool_use_id: "tu-10", is_error: false, preview: "found it after restart" },
      ts: 300,
    });

    const rows = await repo.list("s1");
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({
      dedupe_key: "task:tu-10",
      author_type: "task",
      author_label: "Explore",
      content: "found it after restart",
      edited_ts: 300,
    });
  });
});

// 部署の出力方針で思考の保存を決める (spec/feature/departments.md §9.4)。
describe("SessionMessageService thinking policy per session", () => {
  it("asks the policy with the session id and keeps thinking only where it is enabled", async () => {
    const asked: string[] = [];
    let next: ((ev: ConcordiaEvent) => unknown) | null = null;
    const perSession = new SessionMessageService({
      repo,
      isThinkingEnabled: (sessionId) => {
        asked.push(sessionId);
        return sessionId === "dev-session";
      },
      subscribe: (l) => {
        next = l;
        return () => { next = null; };
      },
      emit: () => undefined,
    });
    perSession.start();
    const thinking = (sessionId: string): ConcordiaEvent => ({
      type: "transcript.frame", target_session_id: sessionId, seq: 1, kind: "thinking", payload: { text: "reasoning" }, ts: 1,
    });

    await next!(thinking("qa-session"));
    await next!(thinking("dev-session"));

    expect(asked).toEqual(["qa-session", "dev-session"]);
    expect(await repo.list("qa-session")).toHaveLength(0);
    expect(await repo.list("dev-session")).toHaveLength(1);
  });
});
