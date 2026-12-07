import { describe, expect, it } from "vitest";
import type { ProjectCodeRow } from "../db/project-codes-repo.js";
import { toProjectCodeOriginView } from "./project-code-origin.js";
import { projectCodesRouter, type ProjectCodesRouterDeps } from "./project-codes.js";

// CC-PCR-ORIGIN-01: project code から登録元の repo origin だけを返す読み取り専用の照会。

const row = (overrides: Partial<ProjectCodeRow> = {}): ProjectCodeRow => ({
  code: "Lo",
  project: "Lorica",
  repo_path: "C:/work/Lorica",
  repo_origin: "https://github.com/LUDIARS/Lorica.git",
  domain_review: 1,
  github_issue_workflow: 0,
  added_by: "test-actor",
  created_at: 1,
  updated_at: 2,
  ...overrides,
} as ProjectCodeRow);

function app(rows: ProjectCodeRow[]) {
  const writes: string[] = [];
  const repo = {
    list: () => rows,
    findByCode: (code: string) => rows.find((item) => item.code === code) ?? null,
    setRevisorWorkflow: () => { writes.push("setRevisorWorkflow"); return null; },
    update: () => { writes.push("update"); return null; },
    remove: () => { writes.push("remove"); return false; },
  } as unknown as ProjectCodesRouterDeps["repo"];
  return { router: projectCodesRouter({ repo, resolveWorkspaceRoots: () => [] }), writes };
}

describe("toProjectCodeOriginView", () => {
  it("returns only the code and a credential-free GitHub origin", () => {
    expect(toProjectCodeOriginView(row())).toEqual({ code: "Lo", repo_origin: "https://github.com/LUDIARS/Lorica.git" });
  });

  it("hides unset or non-GitHub stored values", () => {
    expect(toProjectCodeOriginView(row({ repo_origin: null })).repo_origin).toBeNull();
    expect(toProjectCodeOriginView(row({ repo_origin: "https://user:secret@github.com/LUDIARS/Lorica.git" })).repo_origin).toBeNull();
    expect(toProjectCodeOriginView(row({ repo_origin: "file:///C:/work/Lorica" })).repo_origin).toBeNull();
  });
});

describe("GET /v1/project-codes/:code/origin", () => {
  it("answers with the registered origin and no other registry fields", async () => {
    const { router, writes } = app([row()]);
    const response = await router.request("/Lo/origin");
    expect(response.status).toBe(200);
    expect(await response.json()).toEqual({ code: "Lo", repo_origin: "https://github.com/LUDIARS/Lorica.git" });
    expect(writes).toEqual([]);
  });

  it("matches the code case-sensitively and reports unknown codes as 404", async () => {
    const { router } = app([row()]);
    const response = await router.request("/lo/origin");
    expect(response.status).toBe(404);
    expect(await response.json()).toEqual({ error: "project_code_not_found" });
  });

  it("rejects malformed codes before reading the registry", async () => {
    const { router } = app([row()]);
    const response = await router.request(`/${encodeURIComponent("1bad")}/origin`);
    expect(response.status).toBe(400);
    expect(await response.json()).toEqual({ error: "invalid_project_code" });
  });

  it("is read-only: other methods on the route are not accepted", async () => {
    const { router, writes } = app([row()]);
    const response = await router.request("/Lo/origin", { method: "POST" });
    expect(response.status).toBe(404);
    expect(writes).toEqual([]);
  });
});
