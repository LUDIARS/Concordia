import Database from "better-sqlite3";
import { expect, it, vi } from "vitest";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import { makeDiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import { applyMigrations } from "../db/schema.js";
import { answerAutoLoopQuestion, autoLoopCommand } from "./auto-loop.js";

it("lets a manager toggle one Actio category in the shared repository", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(db);
    const labels = vi.fn(async () => ["運用"]);
    const reply = vi.fn();
    const editReply = vi.fn();
    const deferReply = vi.fn();
    const getString = vi.fn((key: string): string | null => key === "category" ? "　運用 " : null);
    const getBoolean = vi.fn(() => true);
    const interaction = { user: { id: "manager" }, options: { getString, getBoolean }, reply, editReply, deferReply };
    const deps = { autoLoop: { repository, projects: { findByCode: vi.fn() }, canManage: () => true, listCategories: labels } };
    const execute = () => autoLoopCommand.execute(interaction as never, deps as never);
    await execute();
    expect(deferReply).toHaveBeenCalled();
    expect(editReply).toHaveBeenCalled();
    expect(new AutoLoopRepository(db).enabledCategories()).toEqual(new Set(["運用"]));
    getString.mockImplementation(key => key === "category" ? "運用" : "Cc");
    getBoolean.mockReturnValue(false);
    await execute();
    expect(reply).toHaveBeenLastCalledWith(expect.objectContaining({ content: expect.stringContaining("一つ") }));
    expect(repository.enabledCategories()).toEqual(new Set(["運用"]));
    getString.mockImplementation(key => key === "category" ? "運用" : null);
    await execute();
    expect(repository.enabledCategories().size).toBe(0);
    expect(labels).toHaveBeenCalledTimes(1);
  } finally { db.close(); }
});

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
