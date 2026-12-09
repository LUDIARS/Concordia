import { expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { makeDiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import { TriageRepository } from "../taskflow/triage-repository.js";
import { TRIAGE_QUESTION_OPTIONS, TRIAGE_QUESTION_OWNER } from "../taskflow/triage-runtime.js";
import { answerTriageQuestion } from "./actio-triage.js";

it("accepts only a card choice and durably links the human decision to one proposal", async () => {
  const db = makeTestDb();
  const repository = new TriageRepository(testDbPort(db));
  const questions = makeDiscordPendingQuestionsRepo(testDbPort(db));
  const date = "2026-12-03";
  await repository.reserve(date, 1);
  await repository.save({ date, projects: [], discoveryFailed: false, proposalCount: 1 }, [{
    id: "approved-plan", date, bindingKey: "binding", project: "Concordia", label: "重複",
    items: [{ task: { id: "task", title: "対象", revision: "r1" }, reason: "同じ内容" }],
  }]);
  const questionId = (await repository.claimCard("approved-plan", async (tx) => (await makeDiscordPendingQuestionsRepo(tx).insert({
    session_id: TRIAGE_QUESTION_OWNER, question: "閉じますか", options: TRIAGE_QUESTION_OPTIONS,
  })).id))!;
  const controls = { repository, runtime: { read: vi.fn() }, canRun: vi.fn(() => false) };
  expect(await answerTriageQuestion(controls, questions, { question_id: questionId, answer_index: 0 }, "human")).toMatchObject({ status: 404 });
  controls.canRun.mockReturnValue(true);
  expect(await answerTriageQuestion(controls, questions, { question_id: questionId, other_text: "閉じる" }, "human")).toMatchObject({ status: 400 });
  expect(await repository.approved()).toHaveLength(0);
  expect(await answerTriageQuestion(controls, questions, { question_id: questionId, answer_index: 0 }, "human")).toMatchObject({ ok: true });
  expect(await repository.approved()).toMatchObject([{ plan: { id: "approved-plan" }, actor: "human" }]);
  expect(await answerTriageQuestion(controls, questions, { question_id: questionId, answer_index: 0 }, "human")).toMatchObject({ status: 409 });
  db.close();
});
