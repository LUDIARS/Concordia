import { describe, expect, it, vi } from "vitest";
import { Gen5StatusService, toSourceError, type Gen5StatusDeps } from "./project-status.js";
import { Gen5SourceFailure } from "./ports.js";

const NOW = 1_000_000_000;

function deps(overrides: Partial<Gen5StatusDeps> = {}): Gen5StatusDeps {
  return {
    projects: { list: () => [{ code: "ICE", project: "ICE" }] },
    signals: { signals: async () => [{ seq: 6, source: "ig", kind: "playtest-review", summary: "s", observed_at: NOW - 60_000, received_at: NOW - 60_000 }] },
    services: { services: async () => [{ code: "ingenium", name: "Ingenium", state: "running" }] },
    actio: { openTasks: async () => ({ tasks: [{ id: "t1", title: "T", status: "open", executor_type: "ai", sprint_id: null, updated_at: null }], truncated: false }) },
    now: () => NOW,
    ...overrides,
  };
}

describe("Gen5StatusService.projectStatus (契約 C1)", () => {
  it("3 つの源を合わせて返す", async () => {
    const status = await new Gen5StatusService(deps()).projectStatus("ICE");
    expect(status).toMatchObject({
      project_code: "ICE", generated_at: NOW, current_step: 1, signals_error: null,
      services: { error: null }, actio: { tasks: [{ id: "t1" }], truncated: false, error: null },
    });
    expect(status!.steps).toHaveLength(8);
    expect(status!.steps[0]).toMatchObject({ id: 1, state: "active", last_event: { seq: 6 } });
    expect(status!.services.items.find((item) => item.code === "ingenium")).toMatchObject({ state: "running" });
  });

  it("大小違いのコードは登録コードに寄せ、 決まらなければ null", async () => {
    const service = new Gen5StatusService(deps());
    expect((await service.projectStatus("ice"))!.project_code).toBe("ICE");
    expect(await service.projectStatus("nope")).toBeNull();
  });

  it("登録の project 名とコードを Actio の源に渡し、 シグナルの源に登録一覧を渡す", async () => {
    const openTasks = vi.fn(async () => ({ tasks: [], truncated: true }));
    const signals = vi.fn(async () => []);
    await new Gen5StatusService(deps({
      projects: { list: () => [{ code: "Ai", project: "Amicii" }] },
      actio: { openTasks }, signals: { signals },
    })).projectStatus("Ai");
    expect(openTasks).toHaveBeenCalledWith("Ai", "Amicii");
    expect(signals).toHaveBeenCalledWith("Ai", [{ code: "Ai", project: "Amicii" }]);
  });

  it("1 つの源の失敗は他を止めず、 その源の error に理由を入れる (空の成功にしない)", async () => {
    const warn = vi.fn();
    const status = await new Gen5StatusService(deps({
      signals: { signals: async () => { throw new Error("SQLITE_BUSY secret-ish detail"); } },
      services: { services: async () => { throw new Error("connect ECONNREFUSED"); } },
      warn,
    })).projectStatus("ICE");
    expect(status!.current_step).toBeNull();
    expect(status!.steps.every((step) => step.state === "unknown")).toBe(true);
    expect(status!.signals_error).toEqual({ code: "signals_unavailable", message: expect.any(String) });
    expect(status!.signals_error!.message).not.toContain("SQLITE_BUSY");
    expect(status!.services).toEqual({ items: [], error: { code: "excubitor_unavailable", message: expect.any(String) } });
    expect(status!.actio.error).toBeNull();
    expect(status!.actio.tasks).toHaveLength(1);
    expect(warn).toHaveBeenCalledWith("signals", "signals_unavailable");
    expect(warn).toHaveBeenCalledWith("services", "excubitor_unavailable");
  });

  it("Gen5SourceFailure の理由はそのまま返す", async () => {
    const status = await new Gen5StatusService(deps({
      actio: { openTasks: async () => { throw new Gen5SourceFailure("actio_binding_missing", "紐付けなし"); } },
    })).projectStatus("ICE");
    expect(status!.actio).toEqual({ tasks: [], truncated: false, error: { code: "actio_binding_missing", message: "紐付けなし" } });
    expect(status!.signals_error).toBeNull();
  });
});

describe("toSourceError", () => {
  it("Gen5SourceFailure 以外は既定の code と固定文", () => {
    expect(toSourceError(new Error("token=abc"), "actio_unavailable")).toEqual({
      code: "actio_unavailable", message: "Actio からタスクを読めませんでした",
    });
  });
});

describe("契約 C1 の cycle", () => {
  it("最後の cc:gen5-cycle から周回を返し、 変更列を読めなければ null", async () => {
    const cycle = { seq: 9, source: "cc", kind: "gen5-cycle", summary: "周回 2 を開始 (8→1)", observed_at: NOW - 1_000, received_at: NOW - 1_000 };
    const status = await new Gen5StatusService(deps({ signals: { signals: async () => [cycle] } })).projectStatus("ICE");
    expect(status!.cycle).toEqual({ number: 2, started_at: NOW - 1_000 });
    expect(status!.current_step).toBeNull();
    const failed = await new Gen5StatusService(deps({ signals: { signals: async () => { throw new Error("x"); } } })).projectStatus("ICE");
    expect(failed!.cycle).toBeNull();
    expect((await new Gen5StatusService(deps()).projectStatus("ICE"))!.cycle).toBeNull();
  });
});
