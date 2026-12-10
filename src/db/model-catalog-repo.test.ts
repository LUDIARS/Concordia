import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ModelCatalogRepo } from "./model-catalog-repo.js";

describe("ModelCatalogRepo", () => {
  let db: ReturnType<typeof makeTestDb>;
  let repo: ModelCatalogRepo;

  beforeEach(() => {
    db = makeTestDb();
    repo = new ModelCatalogRepo(testDbPort(db));
  });

  it("creates and lists active models sorted by sort_order", async () => {
    await repo.create({ model_id: "b", provider: "claude", sort_order: 20 });
    await repo.create({ model_id: "a", provider: "claude", sort_order: 10 });
    const list = await repo.list();
    expect(list.map((m) => m.model_id)).toEqual(["a", "b"]);
  });

  it("hides inactive models from default list, shows with includeInactive", async () => {
    const m = await repo.create({ model_id: "x", provider: "any" });
    await repo.update(m.id, { is_active: false });
    expect(await repo.list()).toHaveLength(0);
    expect(await repo.list({ includeInactive: true })).toHaveLength(1);
  });

  it("upsert is idempotent on (provider, model_id)", async () => {
    await repo.upsert({ model_id: "dup", provider: "codex", label: "first" });
    await repo.upsert({ model_id: "dup", provider: "codex", label: "second" });
    const list = await repo.list({ includeInactive: true });
    expect(list).toHaveLength(1);
    expect(list[0].label).toBe("second");
  });

  it("same model_id under different providers is allowed", async () => {
    await repo.upsert({ model_id: "shared", provider: "claude" });
    await repo.upsert({ model_id: "shared", provider: "codex" });
    expect(await repo.list({ includeInactive: true })).toHaveLength(2);
  });

  it("rejects duplicate (provider, model_id) on create", async () => {
    await repo.create({ model_id: "dup", provider: "any" });
    await expect(repo.create({ model_id: "dup", provider: "any" })).rejects.toThrow();
  });

  it("updates fields and removes rows", async () => {
    const m = await repo.create({ model_id: "old", provider: "any", label: "L" });
    const updated = await repo.update(m.id, { model_id: "new", label: "L2" });
    expect(updated?.model_id).toBe("new");
    expect(updated?.label).toBe("L2");
    expect(await repo.remove(m.id)).toBe(true);
    expect(await repo.find(m.id)).toBeNull();
  });
});
