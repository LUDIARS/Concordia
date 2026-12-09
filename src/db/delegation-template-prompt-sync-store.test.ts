import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "./delegation-repo.js";
import { DelegationTemplatePromptSyncStore } from "./delegation-template-prompt-sync-store.js";

async function fixture() {
  const { db, port } = makeTestDbPort();
  const repo = new DelegationRepo(port);
  const store = new DelegationTemplatePromptSyncStore(db);
  const template = await repo.createTemplate({
    call_name: "sol",
    title: "Sol",
    target_provider: "codex",
    prompt_template: "original",
  });
  return { repo, store, template };
}

describe("DelegationTemplatePromptSyncStore", () => {
  it("finds templates by id, call name and a renamed alias", async () => {
    const { store, template } = await fixture();

    expect(store.findTemplate(template.id)?.call_name).toBe("sol");
    expect(store.findTemplateByCallName("sol")?.id).toBe(template.id);
    expect(store.findTemplateByCallName("sol-mid")?.id).toBe(template.id);
    expect(store.findTemplateByCallName("unknown")).toBeNull();
    expect(store.listTemplateSummaries().map((row) => row.id)).toContain(template.id);
  });

  it("marks a changed prompt as edited and the async repo sees the same mark", async () => {
    const { repo, store, template } = await fixture();

    store.updatePromptTemplate(template.id, "edited by hand");

    expect(store.findTemplate(template.id)?.prompt_template).toBe("edited by hand");
    expect(store.isTemplatePromptEdited(template.id)).toBe(true);
    expect(await repo.isTemplatePromptEdited(template.id)).toBe(true);
    expect((await repo.findTemplate(template.id))?.prompt_template).toBe("edited by hand");
  });

  it("leaves the edited mark off for migrations and unchanged text", async () => {
    const { store, template } = await fixture();

    store.updatePromptTemplate(template.id, "original");
    expect(store.isTemplatePromptEdited(template.id)).toBe(false);

    store.updatePromptTemplate(template.id, "migrated", { markPromptEdited: false });
    expect(store.findTemplate(template.id)?.prompt_template).toBe("migrated");
    expect(store.isTemplatePromptEdited(template.id)).toBe(false);

    store.markTemplatePromptEdited(template.id);
    expect(store.isTemplatePromptEdited(template.id)).toBe(true);
  });

  it("ignores an unknown template id", async () => {
    const { store } = await fixture();

    expect(() => store.updatePromptTemplate("missing", "x")).not.toThrow();
    expect(store.isTemplatePromptEdited("missing")).toBe(false);
  });
});
