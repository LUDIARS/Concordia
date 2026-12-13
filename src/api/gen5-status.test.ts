import { describe, expect, it, vi } from "vitest";
import { gen5StatusRouter } from "./gen5-status.js";
import type { Gen5ProjectStatus } from "../gen5-flow/application/project-status.js";

const STATUS: Gen5ProjectStatus = {
  project_code: "ICE", generated_at: 1, current_step: null, cycle: null, signals_error: null, steps: [],
  services: { items: [], error: { code: "excubitor_unavailable", message: "m" } },
  actio: { tasks: [], truncated: false, error: null },
};

describe("GET /v1/gen5/projects/:code/status (契約 C1)", () => {
  it("状態を 200 で返し、 源の失敗があっても 200 のまま", async () => {
    const projectStatus = vi.fn(async () => STATUS);
    const res = await gen5StatusRouter({ projectStatus }).request("/projects/ice/status");
    expect(res.status).toBe(200);
    expect(res.headers.get("cache-control")).toBe("no-store");
    expect(await res.json()).toEqual(STATUS);
    expect(projectStatus).toHaveBeenCalledWith("ice");
  });

  it("未登録のコードは 404 project_not_registered", async () => {
    const res = await gen5StatusRouter({ projectStatus: async () => null }).request("/projects/NOPE/status");
    expect(res.status).toBe(404);
    expect(await res.json()).toEqual({ error: "project_not_registered" });
  });
});
