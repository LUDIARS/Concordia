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

  it("asks for missing requirements before any service read", async () => {
    const context = vi.fn();
    const source = { mainRevision: vi.fn(), readTrackedFile: vi.fn() };
    const inspect = createInspector({
      research: { context, specifications: vi.fn() }, source, origin: () => null, judge: vi.fn(),
    });
    expect(await inspect({ ...task, body: "" })).toMatchObject({ kind: "unclear" });
    expect(context).not.toHaveBeenCalled();
    expect(source.mainRevision).not.toHaveBeenCalled();
  });
});
