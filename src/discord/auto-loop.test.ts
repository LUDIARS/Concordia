import Database from "better-sqlite3";
import { expect, it, vi } from "vitest";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import { makeDiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import { applyMigrations } from "../db/schema.js";
import { answerAutoLoopQuestion, autoLoopCommand, autoLoopSavedOnlyNote } from "./auto-loop.js";
import { testDbPort } from "../../tests/helpers/db.js";

it("lets a manager toggle one Actio category in the shared repository", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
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
    expect(await new AutoLoopRepository(testDbPort(db)).enabledCategories()).toEqual(new Set(["運用"]));
    getString.mockImplementation(key => key === "category" ? "運用" : "Cc");
    getBoolean.mockReturnValue(false);
    await execute();
    expect(reply).toHaveBeenLastCalledWith(expect.objectContaining({ content: expect.stringContaining("一つ") }));
    expect(await repository.enabledCategories()).toEqual(new Set(["運用"]));
    getString.mockImplementation(key => key === "category" ? "運用" : null);
    await execute();
    expect((await repository.enabledCategories()).size).toBe(0);
    expect(labels).toHaveBeenCalledTimes(1);
  } finally { db.close(); }
});

it("lets a manager switch stampede mode alone and rejects it combined with a project", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
    const reply = vi.fn();
    const getString = vi.fn((key: string): string | null => key === "mode" ? "stampede" : null);
    const getBoolean = vi.fn(() => true);
    const interaction = { user: { id: "manager" }, options: { getString, getBoolean }, reply };
    const deps = { autoLoop: { repository, projects: { findByCode: vi.fn() }, canManage: () => true } };
    const execute = () => autoLoopCommand.execute(interaction as never, deps as never);
    await execute();
    expect(await repository.stampede()).toBe(true);
    expect(reply).toHaveBeenLastCalledWith(expect.objectContaining({ content: expect.stringContaining("ON") }));
    getString.mockImplementation(key => key === "mode" ? "stampede" : key === "project" ? "Cc" : null);
    getBoolean.mockReturnValue(false);
    await execute();
    expect(reply).toHaveBeenLastCalledWith(expect.objectContaining({ content: expect.stringContaining("一つ") }));
    expect(await repository.stampede()).toBe(true);
    getString.mockImplementation(key => key === "mode" ? "stampede" : null);
    await execute();
    expect(await repository.stampede()).toBe(false);
  } finally { db.close(); }
});

it("rejects legacy approval card responses and accepts clarification answers", async () => {
  const db = new Database(":memory:");
  try {
    applyMigrations(db);
    const questions = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const repository = new AutoLoopRepository(testDbPort(db));
    const approval = await questions.insert({ session_id: AUTO_LOOP_QUESTION_OWNER, question: "進めますか？", options: ["承認", "保留"] });
    const clarification = await questions.insert({ session_id: AUTO_LOOP_QUESTION_OWNER, question: "どの API ですか？", options: [] });
    const task = { project: "Cc", reference: "actio:task", title: "task", repoPath: "/cc", status: "pending",
      priority: "medium", createdAt: "2026-12-01T00:00:00Z" };
    await repository.record(task, "v1", "approval", "設計判断", 0, approval.id);
    expect(await answerAutoLoopQuestion(questions, repository, { question_id: approval.id, answer_index: 0 })).toMatchObject({ status: 404 });
    expect((await questions.findById(approval.id))?.answered_at).toBeNull();

    await repository.record(task, "v2", "unclear", "どの API ですか？", 0, clarification.id);
    expect(await answerAutoLoopQuestion(questions, repository, { question_id: clarification.id, other_text: "API v2" }))
      .toEqual({ ok: true, answer_text: "API v2" });
    expect(await answerAutoLoopQuestion(questions, repository, { question_id: clarification.id, other_text: "API v3" }))
      .toMatchObject({ status: 409 });
  } finally { db.close(); }
});

it("tells the manager that turning a target ON only saves it while the patrol is stopped", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
    const reply = vi.fn();
    const getString = vi.fn((key: string): string | null => key === "mode" ? "stampede" : null);
    const getBoolean = vi.fn(() => true);
    const interaction = { user: { id: "manager" }, options: { getString, getBoolean }, reply };
    const deps = { autoLoop: { repository, projects: { findByCode: vi.fn() }, canManage: () => true } };
    await autoLoopCommand.execute(interaction as never, deps as never);
    expect(reply).toHaveBeenLastCalledWith(expect.objectContaining({ content: expect.stringContaining("保存しただけで動きません") }));
    expect(autoLoopSavedOnlyNote(false)).toBe("");
    expect(autoLoopSavedOnlyNote(true)).not.toMatch(/[0-9$%]/);
  } finally { db.close(); }
});
