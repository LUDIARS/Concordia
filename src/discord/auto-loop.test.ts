import Database from "better-sqlite3";
import { expect, it } from "vitest";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import { makeDiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import { applyMigrations } from "../db/schema.js";
import { answerAutoLoopQuestion } from "./auto-loop.js";

it("accepts only the explicit approval choice for a heavy task card", () => {
  const db = new Database(":memory:");
  try {
    applyMigrations(db);
    const questions = makeDiscordPendingQuestionsRepo(db);
    const repository = new AutoLoopRepository(db);
    const row = questions.insert({ session_id: AUTO_LOOP_QUESTION_OWNER, question: "進めますか？", options: ["承認", "保留"] });
    expect(answerAutoLoopQuestion(questions, repository, { question_id: row.id, answer_index: 0 })).toMatchObject({ status: 404 });
    repository.record({ project: "Cc", reference: "actio:task", title: "task", repoPath: "/cc", status: "pending",
      priority: "medium", createdAt: "2026-12-01T00:00:00Z" }, "v1", "approval", "設計判断", 0, row.id);
    expect(answerAutoLoopQuestion(questions, repository, { question_id: row.id, other_text: "承認" })).toMatchObject({ status: 400 });
    expect(answerAutoLoopQuestion(questions, repository, { question_id: row.id, answer_index: 0 })).toEqual({ ok: true, answer_text: "承認" });
    expect(questions.findById(row.id)?.answer_index).toBe(0);
    expect(answerAutoLoopQuestion(questions, repository, { question_id: row.id, answer_index: 1 })).toMatchObject({ status: 409 });
  } finally { db.close(); }
});
