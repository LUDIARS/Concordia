import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "../db/schema.js";
import type { GeniusCard } from "../inquiry/genius-client.js";
import { DirectorRepo } from "./repo.js";

describe("DirectorRepo", () => {
  it("does not overwrite a step that changed after a patrol read", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new DirectorRepo(testDbPort(db));
    await repo.createCase({
      id: "case-cas",
      title: "競合防止",
      goal: "人間の更新を守る",
      project: "Cc",
      session_id: null,
      team_id: "team-1",
      created_at: 100,
      updated_at: 100,
    }, [{
      id: "step-cas",
      case_id: "case-cas",
      sequence: 1,
      kind: "implement",
      title: "実装",
      status: "pending",
      task_path: null,
      delegation_run_id: null,
      local_pr_id: null,
      confirm_run_id: null,
      handoff_note: null,
      created_at: 100,
      updated_at: 100,
    }]);

    await repo.updateStepStatus({
      id: "step-cas",
      status: "cancelled",
      handoff_note: "human decision",
      updated_at: 200,
    });
    expect(await repo.assignStepRun({
      id: "step-cas",
      delegation_run_id: "run-late",
      updated_at: 300,
      expected_status: "pending",
    })).toBeNull();
    expect(await repo.updateStepStatus({
      id: "step-cas",
      status: "completed",
      handoff_note: undefined,
      updated_at: 300,
      expected_status: "active",
    })).toBeNull();
    expect(await repo.findStep("step-cas")).toMatchObject({
      status: "cancelled",
      delegation_run_id: null,
      handoff_note: "human decision",
      updated_at: 200,
    });
    db.close();
  });

  it("advances the case timestamp when a decision is recorded", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new DirectorRepo(testDbPort(db));
    await repo.createCase({
      id: "case-1",
      title: "判断監査",
      goal: "更新時刻を保つ",
      project: "Cc",
      session_id: null,
      team_id: null,
      created_at: 100,
      updated_at: 100,
    }, [{
      id: "step-1",
      case_id: "case-1",
      sequence: 1,
      kind: "review",
      title: "レビュー",
      status: "active",
      task_path: null,
      delegation_run_id: null,
      local_pr_id: null,
      confirm_run_id: null,
      handoff_note: null,
      created_at: 100,
      updated_at: 100,
    }]);

    await repo.createDecision({
      id: "decision-1",
      case_id: "case-1",
      step_id: "step-1",
      kind: "design",
      question: "進めるか",
      facts: [],
      options: [],
      impact: "次工程",
      decision: "self_judge",
      instruction: "通常判断で進める",
      genius_available: false,
      genius_cards: [],
      created_at: 200,
    });

    expect((await repo.findCase("case-1"))?.updated_at).toBe(200);
    await repo.createDecision({
      id: "decision-2",
      case_id: "case-1",
      step_id: "step-1",
      kind: "design",
      question: "再確認するか",
      facts: [],
      options: [],
      impact: "次工程",
      decision: "self_judge",
      instruction: "通常判断で進める",
      genius_available: false,
      genius_cards: [],
      created_at: 150,
    });
    expect((await repo.findCase("case-1"))?.updated_at).toBe(200);
    db.close();
  });

  it("returns the latest persisted case for only the requested session", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new DirectorRepo(testDbPort(db));
    await repo.createCase({
      id: "older-case",
      title: "古い計画",
      goal: "同じセッションの履歴を残す",
      project: "Cc",
      session_id: "session-1",
      team_id: null,
      created_at: 100,
      updated_at: 100,
    }, []);
    await repo.createCase({
      id: "latest-case",
      title: "最新の計画",
      goal: "承認対象を特定する",
      project: "Cc",
      session_id: "session-1",
      team_id: null,
      created_at: 200,
      updated_at: 300,
    }, []);
    await repo.createCase({
      id: "other-session-case",
      title: "別セッションの計画",
      goal: "セッション境界を守る",
      project: "Cc",
      session_id: "session-2",
      team_id: null,
      created_at: 250,
      updated_at: 400,
    }, []);

    expect(await repo.findLatestCaseForSession("session-1")).toEqual({
      id: "latest-case",
      title: "最新の計画",
      goal: "承認対象を特定する",
      project: "Cc",
      session_id: "session-1",
      team_id: null,
      created_at: 200,
      updated_at: 300,
    });
    expect(await repo.findLatestCaseForSession("unknown-session")).toBeNull();
    db.close();
  });

  it.each([
    "not-json",
    JSON.stringify({ id: "card-1" }),
    JSON.stringify([{ id: "card-1", title: "判断", score: "high" }]),
    JSON.stringify([{ id: "card-1", title: "判断", score: 0.9, tags: ["ok", 1] }]),
  ])("does not expose malformed persisted Genius cards: %s", async (cardsJson) => {
    const db = new Database(":memory:");
    applyMigrations(db);
    db.prepare(`
      INSERT INTO director_decisions(
        id, case_id, step_id, kind, question, facts_json, options_json, impact, decision,
        instruction, genius_available, genius_cards_json, created_at
      ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `).run(
      "decision-1",
      "case-1",
      "step-1",
      "design",
      "question",
      "[]",
      "[]",
      "impact",
      "proceed",
      "instruction",
      1,
      cardsJson,
      1,
    );

    expect((await new DirectorRepo(testDbPort(db)).listDecisions("case-1"))[0].genius_cards).toEqual([]);
    db.close();
  });

  it("returns only validated Genius card fields", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    db.prepare(`
      INSERT INTO director_decisions(
        id, case_id, step_id, kind, question, facts_json, options_json, impact, decision,
        instruction, genius_available, genius_cards_json, created_at
      ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `).run(
      "decision-1",
      "case-1",
      "step-1",
      "design",
      "question",
      "[]",
      "[]",
      "impact",
      "proceed",
      "instruction",
      1,
      JSON.stringify([{
        id: "card-1",
        title: "判断",
        score: 0.9,
        judgment: "進める",
        internal_path: "C:/private",
      }]),
      1,
    );

    expect((await new DirectorRepo(testDbPort(db)).listDecisions("case-1"))[0].genius_cards).toEqual([{
      id: "card-1",
      title: "判断",
      score: 0.9,
      judgment: "進める",
    }]);
    db.close();
  });

  it("sanitizes Genius cards before storing and returning a new decision", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new DirectorRepo(testDbPort(db));
    const saved = await repo.createDecision({
      id: "decision-1",
      case_id: "case-1",
      step_id: "step-1",
      kind: "design",
      question: "question",
      facts: [],
      options: [],
      impact: "impact",
      decision: "proceed",
      instruction: "instruction",
      genius_available: true,
      genius_cards: [{
        id: "card-1",
        title: "判断",
        score: 0.9,
        judgment: "進める",
        internal_path: "C:/private",
      } as GeniusCard & { internal_path: string }],
      created_at: 1,
    });

    expect(saved.genius_cards).toEqual([{
      id: "card-1",
      title: "判断",
      score: 0.9,
      judgment: "進める",
    }]);
    expect((await repo.listDecisions("case-1"))[0].genius_cards).toEqual(saved.genius_cards);
    db.close();
  });

  it("appends a step with a tail sequence", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new DirectorRepo(testDbPort(db));
    await repo.createCase({
      id: "case-app",
      title: "タスク整理",
      goal: "追加 step を巡回可能にする",
      project: "Cc",
      session_id: null,
      team_id: "team-1",
      created_at: 100,
      updated_at: 100,
    }, [{
      id: "step-app-1",
      case_id: "case-app",
      sequence: 1,
      kind: "implement",
      title: "既存",
      status: "completed",
      task_path: null,
      delegation_run_id: null,
      local_pr_id: null,
      confirm_run_id: null,
      handoff_note: null,
      created_at: 100,
      updated_at: 100,
    }]);

    const appended = await repo.appendStep({
      id: "step-app-2",
      case_id: "case-app",
      kind: "delegate",
      title: "Memoria #12",
      status: "pending",
      task_path: null,
      delegation_run_id: null,
      local_pr_id: null,
      confirm_run_id: null,
      handoff_note: "Memoria #12: タスク整理からの追加",
      created_at: 200,
      updated_at: 200,
    });

    expect(appended).toMatchObject({ id: "step-app-2", sequence: 2, status: "pending" });
    expect((await repo.listSteps("case-app")).map((step) => step.sequence)).toEqual([1, 2]);
    expect((await repo.findCase("case-app"))?.updated_at).toBe(200);
    expect(await repo.appendStep({
      id: "step-app-3",
      case_id: "case-none",
      kind: "delegate",
      title: "宛先なし",
      status: "pending",
      task_path: null,
      delegation_run_id: null,
      local_pr_id: null,
      confirm_run_id: null,
      handoff_note: null,
      created_at: 300,
      updated_at: 300,
    })).toBeNull();
    db.close();
  });
});

describe("DirectorRepo inquiry guards", () => {
  async function seed() {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new DirectorRepo(testDbPort(db));
    await repo.createCase({
      id: "case-inq",
      title: "問診ガード",
      goal: "人間への問いを重ねない",
      project: "Cc",
      session_id: null,
      team_id: "team-1",
      created_at: 100,
      updated_at: 100,
    }, [{
      id: "step-inq",
      case_id: "case-inq",
      sequence: 1,
      kind: "implement",
      title: "実装",
      status: "pending",
      task_path: null,
      delegation_run_id: null,
      local_pr_id: null,
      confirm_run_id: null,
      handoff_note: null,
      created_at: 100,
      updated_at: 100,
    }]);
    return { db, repo };
  }

  async function askHuman(repo: DirectorRepo, id: string, answeredAt: number | null) {
    await repo.createDecision({
      id,
      case_id: "case-inq",
      step_id: "step-inq",
      kind: "design",
      question: "どちらを採るか",
      facts: [],
      options: ["A", "B"],
      impact: "設計が変わる",
      decision: "ask_human",
      instruction: "人間に聞く",
      genius_available: false,
      genius_cards: [] as GeniusCard[],
      created_at: 200,
      human_answered_at: answeredAt,
    });
  }

  it("reports an unanswered ask_human decision at the case level", async () => {
    const { repo } = await seed();
    expect(await repo.hasUnansweredAskHumanDecisionsForCase("case-inq")).toBe(false);
    await askHuman(repo, "dec-1", null);
    expect(await repo.hasUnansweredAskHumanDecisionsForCase("case-inq")).toBe(true);
  });

  it("clears once the human has answered", async () => {
    const { repo } = await seed();
    await askHuman(repo, "dec-1", null);
    await repo.recordHumanAnswer("dec-1", "A", 300);
    expect(await repo.hasUnansweredAskHumanDecisionsForCase("case-inq")).toBe(false);
  });

  it("does not leak another case's decisions", async () => {
    const { repo } = await seed();
    await askHuman(repo, "dec-1", null);
    expect(await repo.hasUnansweredAskHumanDecisionsForCase("case-other")).toBe(false);
  });

  it("persists the stall counter across reads and defaults to 0", async () => {
    const { db, repo } = await seed();
    expect(await repo.getStallTicks("case-inq")).toBe(0);
    expect(await repo.getStallTicks("case-missing")).toBe(0);
    await repo.setStallTicks("case-inq", 3);
    expect(await new DirectorRepo(testDbPort(db)).getStallTicks("case-inq")).toBe(3);
  });

  it("does not touch updated_at when writing the stall counter", async () => {
    const { db, repo } = await seed();
    await repo.setStallTicks("case-inq", 2);
    const row = db.prepare("SELECT updated_at FROM director_cases WHERE id = ?").get("case-inq") as { updated_at: number };
    expect(row.updated_at).toBe(100);
  });
});
