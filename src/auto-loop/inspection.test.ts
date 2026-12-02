import { resolve } from "node:path";
import { describe, expect, it, vi } from "vitest";
import { createInspector } from "./inspection.js";
import type { TaskForInspection } from "./tick.js";

const repoPath = resolve("fixture-project");
const revision = "a".repeat(40);
const sourcePath = "src/work-modes/work-mode.ts";
const task: TaskForInspection = {
  project: "Cc", repoPath, reference: "actio:fixture", title: "work modes",
  status: "pending", priority: null, createdAt: "2026-12-01T00:00:00Z", body: "work mode metadata", assigned: false,
};

const context = {
  specClauses: [], existingDomains: ["work-modes"],
  exemplars: [{ sourceRange: { filePath: resolve(repoPath, sourcePath), start: { line: 20 } } }],
};

describe("auto-loop inspection", () => {
  it("accepts only implementation citations tied to loaded source", async () => {
    const judge = vi.fn(async () => '{"kind":"implemented","evidence":[0]}');
    const sourceText = Array.from({ length: 20 }, (_, i) => `line ${i + 1}`).join("\n");
    const source = { mainRevision: vi.fn(async () => revision), readTrackedFile: vi.fn(async () => sourceText) };
    const inspect = createInspector({
      research: { context: async () => context, specifications: async () => ({ spec: "work modes" }) },
      origin: () => "LUDIARS/Concordia", source, judge,
    });
    expect(await inspect(task)).toMatchObject({ kind: "implemented",
      evidence: [`${sourcePath}:16 (${revision.slice(0, 12)})`] });
    expect(source.mainRevision).toHaveBeenCalledWith(repoPath);
    expect(source.readTrackedFile).toHaveBeenCalledWith(repoPath, revision, sourcePath);
    expect(judge).toHaveBeenCalledWith(expect.stringContaining("line 16"));
    judge.mockResolvedValueOnce('{"kind":"implemented","evidence":[5]}');
    await expect(inspect(task)).rejects.toThrow("unknown evidence citation");
    source.readTrackedFile.mockResolvedValueOnce(" ");
    await expect(inspect(task)).rejects.toThrow("unknown evidence citation");
    source.readTrackedFile.mockRejectedValueOnce(new Error("source missing"));
    await expect(inspect(task)).rejects.toThrow("unknown evidence citation");
  });

  it("starts from the task text when reference material cannot be read", async () => {
    const context = vi.fn().mockRejectedValue(new Error("down"));
    const source = { mainRevision: vi.fn().mockRejectedValue(new Error("down")), readTrackedFile: vi.fn() };
    const judge = vi.fn();
    const inspect = createInspector({
      research: { context, specifications: vi.fn().mockRejectedValue(new Error("down")) }, source, origin: () => null, judge,
    });
    expect(await inspect({ ...task, body: "" })).toMatchObject({ kind: "ready", heavy: true });
    expect(judge).not.toHaveBeenCalled();
  });

  it("turns an unclear verdict into a ready one that keeps the question as its assumption", async () => {
    const source = { mainRevision: vi.fn().mockResolvedValue("a".repeat(40)), readTrackedFile: vi.fn() };
    const judge = vi.fn().mockResolvedValue('{"kind":"unclear","question":"which API?"}');
    const inspect = createInspector({
      research: { context: vi.fn().mockResolvedValue({ specClauses: [], exemplars: [], existingDomains: [] }), specifications: vi.fn().mockResolvedValue({}) },
      source, origin: () => null, judge,
    });
    expect(await inspect(task)).toMatchObject({ kind: "ready", reason: expect.stringContaining("which API?") });
  });
});
