import { describe, expect, it, vi } from "vitest";
import type { ActioBinding } from "../../taskflow/actio-binding.js";
import { ActioGen5Tasks, gen5ActioTaskQuery, selectGen5ActioBinding } from "./actio-tasks.js";
import { Gen5SourceFailure } from "../application/ports.js";

function binding(overrides: Partial<ActioBinding> = {}): ActioBinding {
  return {
    repoPath: "D:/LUDIARS/ICE", project: "ICE", projectId: "ICE", ownerId: "actio-local",
    authMode: "loopback", subsidiaryId: null, teamId: null, ...overrides,
  } as ActioBinding;
}

function task(id: string) {
  return { id, title: `title ${id}`, status: "open", executorType: "ai", sprintId: "s1", updatedAt: "2026-12-13T00:00:00.000Z", extra: 1 };
}

describe("selectGen5ActioBinding (CC-GEN5-STATUS-05)", () => {
  it("無ければ missing、 1 つならそれ、 複数ならコードと projectId が一致する 1 つ、 決まらなければ ambiguous", () => {
    expect(() => selectGen5ActioBinding([], "ICE")).toThrow(expect.objectContaining({ code: "actio_binding_missing" }));
    const only = binding({ projectId: "other" });
    expect(selectGen5ActioBinding([only], "ICE")).toBe(only);
    const exact = binding();
    expect(selectGen5ActioBinding([binding({ projectId: "x" }), exact], "ICE")).toBe(exact);
    expect(() => selectGen5ActioBinding([binding({ teamId: "a" }), binding({ teamId: "b" })], "ICE"))
      .toThrow(expect.objectContaining({ code: "actio_binding_ambiguous" }));
  });
});

describe("gen5ActioTaskQuery", () => {
  it("project は binding の projectId、 終わっていない状態だけ、 team があれば team_id", () => {
    expect(Object.fromEntries(gen5ActioTaskQuery({ projectId: "P1", teamId: null }))).toEqual({
      scope: "all", project: "P1", status: "open,in_progress,blocked",
    });
    expect(gen5ActioTaskQuery({ projectId: "P1", teamId: "T1" }).get("team_id")).toBe("T1");
  });
});

describe("ActioGen5Tasks.openTasks", () => {
  it("登録の project 名で binding を引き、 タスクを Cc の項目名に写す", async () => {
    const bindings = vi.fn(async () => [binding({ projectId: "ice-actio" })]);
    const request = vi.fn(async () => ({ tasks: [task("t1"), { id: "t2", title: "x", status: "blocked" }] }));
    const result = await new ActioGen5Tasks({ request }, bindings).openTasks("ICE", "ICE");
    expect(bindings).toHaveBeenCalledWith({ project: "ICE" });
    expect(request).toHaveBeenCalledWith(expect.objectContaining({ projectId: "ice-actio" }), "GET",
      expect.stringMatching(/^\/api\/tasks\?.*project=ice-actio.*/));
    expect(result).toEqual({
      truncated: false,
      tasks: [
        { id: "t1", title: "title t1", status: "open", executor_type: "ai", sprint_id: "s1", updated_at: "2026-12-13T00:00:00.000Z" },
        { id: "t2", title: "x", status: "blocked", executor_type: null, sprint_id: null, updated_at: null },
      ],
    });
  });

  it("上限のページ数を超える続きがあれば truncated", async () => {
    let page = 0;
    const request = vi.fn(async () => { page += 1; return { tasks: [task(`t${page}`)], nextCursor: `c${page}` }; });
    const result = await new ActioGen5Tasks({ request }, async () => [binding()], 2).openTasks("ICE", "ICE");
    expect(result.truncated).toBe(true);
    expect(result.tasks.map((t) => t.id)).toEqual(["t1", "t2"]);
  });

  it("Actio に届かない・形が違うときは actio_unavailable", async () => {
    const down = new ActioGen5Tasks({ request: async () => { throw new Error("Actio task service unavailable"); } }, async () => [binding()]);
    await expect(down.openTasks("ICE", "ICE")).rejects.toMatchObject({ code: "actio_unavailable" });
    const odd = new ActioGen5Tasks({ request: async () => ({ items: [] }) }, async () => [binding()]);
    await expect(odd.openTasks("ICE", "ICE")).rejects.toBeInstanceOf(Gen5SourceFailure);
  });

  it("binding の読み手が ambiguous を投げたら actio_binding_ambiguous、 それ以外は actio_unavailable", async () => {
    const request = vi.fn();
    await expect(new ActioGen5Tasks({ request }, async () => { throw new Error("Actio project registration is ambiguous"); })
      .openTasks("ICE", "ICE")).rejects.toMatchObject({ code: "actio_binding_ambiguous" });
    await expect(new ActioGen5Tasks({ request }, async () => { throw new Error("Actio task service unavailable"); })
      .openTasks("ICE", "ICE")).rejects.toMatchObject({ code: "actio_unavailable" });
    expect(request).not.toHaveBeenCalled();
  });
});
