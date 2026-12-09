import { describe, expect, it } from "vitest";
import {
  answerPendingQuestion,
  type AnswerQuestionDeps,
  type AnswerQuestionStore,
} from "./answer-question.js";
import { eventBus } from "../events.js";

const SESSION = "lictor-test-session";

function makeDeps(rowOverrides: Partial<NonNullable<Awaited<ReturnType<AnswerQuestionStore["findById"]>>>> = {}): {
  deps: AnswerQuestionDeps;
  calls: { marked: unknown[]; events: unknown[] };
} {
  const row = {
    id: 42,
    session_id: SESSION,
    options: [{ label: "案A" }, { label: "案B" }, { label: "案C" }],
    answered_at: null as number | null,
    answer_index: null as number | null,
    answer_text: null as string | null,
    ...rowOverrides,
  };
  const calls = { marked: [] as unknown[], events: [] as unknown[] };
  const deps: AnswerQuestionDeps = {
    sessions: {
      findSession: (id) => (id === SESSION ? { id } : null),
      appendEvent: (e) => { calls.events.push(e); },
    },
    questions: {
      findById: async (id) => (id === row.id ? row : null),
      markAnswered: async (...a) => { calls.marked.push(["single", ...a]); },
      markAnsweredMulti: async (...a) => { calls.marked.push(["multi", ...a]); },
      markAnsweredOther: async (...a) => { calls.marked.push(["other", ...a]); },
    },
    now: () => 1_000,
  };
  return { deps, calls };
}

describe("answerPendingQuestion", () => {
  it("回答者 genius を event と session event に残す (SPEC-GOAL-STOP-Q-06)", async () => {
    const { deps, calls } = makeDeps();
    const emitted: unknown[] = [];
    const unsub = eventBus.subscribe((ev) => {
      if ((ev as { type?: string }).type === "question.answered") emitted.push(ev);
    });
    try {
      const r = await answerPendingQuestion(deps, SESSION, { question_id: 42, other_text: "[Genius 判断] 進める" }, { answeredBy: "genius" });
      expect(r.ok).toBe(true);
      expect(emitted[0]).toMatchObject({ question_id: 42, answer_index: -1, answered_by: "genius" });
      expect(calls.events[0]).toMatchObject({ kind: "question_answered", payload: { answered_by: "genius" } });
      // 人の回答には付けない。
      const human = makeDeps();
      await answerPendingQuestion(human.deps, SESSION, { question_id: 42, answer_index: 0 });
      expect(human.calls.events[0]).not.toHaveProperty("payload.answered_by");
    } finally {
      unsub();
    }
  });

  it("単一選択: label を確定し question.answered を emit する", async () => {
    const { deps, calls } = makeDeps();
    const emitted: unknown[] = [];
    const unsub = eventBus.subscribe((ev) => {
      if ((ev as { type?: string }).type === "question.answered") emitted.push(ev);
    });
    try {
      const r = answerPendingQuestion(deps, SESSION, { question_id: 42, answer_index: 1 });
      expect(await r).toEqual({ ok: true, answer_text: "案B" });
      expect(calls.marked).toEqual([["single", 42, 1, "案B"]]);
      expect(emitted).toHaveLength(1);
      expect(emitted[0]).toMatchObject({ question_id: 42, answer_index: 1, answer_text: "案B" });
      expect(calls.events).toHaveLength(1);
    } finally {
      unsub();
    }
  });

  it("複数選択: labels を ', ' 結合する", async () => {
    const { deps, calls } = makeDeps();
    const r = answerPendingQuestion(deps, SESSION, { question_id: 42, answer_indices: [0, 2] });
    expect(await r).toEqual({ ok: true, answer_text: "案A, 案C" });
    expect(calls.marked).toEqual([["multi", 42, [0, 2], "案A, 案C"]]);
  });

  it("自由文: other_text をそのまま使う (index は -1)", async () => {
    const { deps, calls } = makeDeps();
    const r = answerPendingQuestion(deps, SESSION, { question_id: 42, other_text: "自由回答です" });
    expect(await r).toEqual({ ok: true, answer_text: "自由回答です" });
    expect(calls.marked).toEqual([["other", 42, "自由回答です"]]);
    expect(calls.events[0]).toMatchObject({ payload: { answer_index: -1 } });
  });

  it("範囲外 index は 400", async () => {
    const { deps } = makeDeps();
    expect(await answerPendingQuestion(deps, SESSION, { question_id: 42, answer_index: 9 })).toEqual({
      ok: false,
      status: 400,
      error: "answer_index_out_of_range",
    });
    expect(await answerPendingQuestion(deps, SESSION, { question_id: 42, answer_indices: [0, 9] })).toEqual({
      ok: false,
      status: 400,
      error: "answer_index_out_of_range",
    });
    expect(await answerPendingQuestion(deps, SESSION, { question_id: 42, answer_indices: [] })).toEqual({
      ok: false,
      status: 400,
      error: "answer_index_out_of_range",
    });
  });

  it("回答済みは 409 で、確定内容も返す", async () => {
    // 委託の親子が同じ質問を裁きにいくと片方は必ず 409 になる。error 文字列だけでは
    // 「自分の回答が採用されたのか」すら分からず、親は異常か正常かを切り分けられない。
    const { deps } = makeDeps({ answered_at: 999, answer_index: 1, answer_text: "案B" });
    expect(await answerPendingQuestion(deps, SESSION, { question_id: 42, answer_index: 0 })).toEqual({
      ok: false,
      status: 409,
      error: "already_answered",
      answered: { answered_at: 999, answer_index: 1, answer_text: "案B" },
    });
  });

  it("閉鎖済みは 409 で、回答更新やイベント送信を行わない", async () => {
    const { deps, calls } = makeDeps({ closed_at: 999 });

    expect(await answerPendingQuestion(deps, SESSION, { question_id: 42, answer_index: 0 })).toEqual({
      ok: false,
      status: 409,
      error: "question_closed",
    });
    expect(calls.marked).toEqual([]);
    expect(calls.events).toEqual([]);
  });

  it("question / session 不一致は 404", async () => {
    const { deps } = makeDeps();
    expect(await answerPendingQuestion(deps, SESSION, { question_id: 7, answer_index: 0 })).toMatchObject({
      ok: false,
      status: 404,
    });
    expect(await answerPendingQuestion(deps, "other-session", { question_id: 42, answer_index: 0 })).toMatchObject({
      ok: false,
      status: 404,
    });
  });
});
