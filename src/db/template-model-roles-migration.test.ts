import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "./delegation-repo.js";
import { migrateTemplateModelsToRoles } from "./template-model-roles-migration.js";

async function template(repo: DelegationRepo, call_name: string, target_provider: string, model: string | null) {
  return await repo.createTemplate({ call_name, title: call_name, target_provider: target_provider as "claude", model, prompt_template: "x" });
}

describe("migrateTemplateModelsToRoles (migration 148)", () => {
  it("moves Claude and Codex model IDs to role names", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    const rows = {
      opus: await template(repo, "t-opus", "claude", "claude-opus-5-5"),
      opus1m: await template(repo, "t-opus-1m", "claude", "claude-opus-5-5[1m]"),
      sonnet: await template(repo, "t-sonnet", "claude", "claude-sonnet-5"),
      haiku: await template(repo, "t-haiku", "claude", "claude-haiku-4-5-20251001"),
      fable: await template(repo, "t-fable", "claude", "claude-fable-5-1"),
      sol: await template(repo, "t-sol", "codex", "gpt-6.2-sol"),
      astra: await template(repo, "t-astra", "codex-sdk", "gpt-6-astra"),
      luna: await template(repo, "t-luna", "codex", "gpt-6-luna"),
      terra: await template(repo, "t-terra", "codex", "gpt-5.6-terra"),
    };
    migrateTemplateModelsToRoles(db);
    const model = async (id: string) => (await repo.findTemplate(id))?.model;
    expect(await model(rows.opus.id)).toBe("opus");
    expect(await model(rows.opus1m.id)).toBe("opus[1m]");
    expect(await model(rows.sonnet.id)).toBe("sonnet");
    expect(await model(rows.haiku.id)).toBe("haiku");
    expect(await model(rows.fable.id)).toBe("fable");
    expect(await model(rows.sol.id)).toBe("sol");
    expect(await model(rows.astra.id)).toBe("astra");
    expect(await model(rows.luna.id)).toBe("luna");
    expect(await model(rows.terra.id)).toBe("luna");
  });

  it("leaves other providers, unknown IDs and a pinned sol-6-1 untouched", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    const mismatched = await template(repo, "t-mismatch", "codex", "claude-opus-5-5");
    const local = await template(repo, "t-local", "gemma4-12", "auto");
    const other = await template(repo, "t-other", "codex", "gpt-5.3-codex");
    const pinned = await template(repo, "sol-6-1", "codex", "gpt-6.1-sol");
    migrateTemplateModelsToRoles(db);
    expect((await repo.findTemplate(mismatched.id))?.model).toBe("claude-opus-5-5");
    expect((await repo.findTemplate(local.id))?.model).toBe("auto");
    expect((await repo.findTemplate(other.id))?.model).toBe("gpt-5.3-codex");
    expect((await repo.findTemplate(pinned.id))?.model).toBe("gpt-6.1-sol");
  });

  it("migrates a sol-6-1 row that still follows the role", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    const following = await template(repo, "sol-6-1", "codex", "gpt-6.2-sol");
    await repo.trackTemplateModel(following.id);
    migrateTemplateModelsToRoles(db);
    expect((await repo.findTemplate(following.id))?.model).toBe("sol");
  });
});
