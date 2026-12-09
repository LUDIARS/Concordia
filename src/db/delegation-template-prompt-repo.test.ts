import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "./delegation-repo.js";
import { DelegationTemplatePromptRepo } from "./delegation-template-prompt-repo.js";

async function fixture() {
  const { port } = makeTestDbPort();
  const repo = new DelegationRepo(port);
  const store = new DelegationTemplatePromptRepo(port);
  const template = await repo.createTemplate({
    call_name: "sol",
    title: "Sol",
    target_provider: "codex",
    prompt_template: "original",
  });
  return { repo, store, template };
}

describe("DelegationTemplatePromptRepo", () => {
  it("finds templates by id, call name and a renamed alias", async () => {
    const { store, template } = await fixture();

    expect((await store.findTemplate(template.id))?.call_name).toBe("sol");
    expect((await store.findTemplateByCallName("sol"))?.id).toBe(template.id);
    expect((await store.findTemplateByCallName("sol-mid"))?.id).toBe(template.id);
    expect(await store.findTemplateByCallName("unknown")).toBeNull();
    expect((await store.listTemplateSummaries()).map((row) => row.id)).toContain(template.id);
  });

  it("marks a changed prompt as edited and the async repo sees the same mark", async () => {
    const { repo, store, template } = await fixture();

    await store.updatePromptTemplate(template.id, "edited by hand");

    expect((await store.findTemplate(template.id))?.prompt_template).toBe("edited by hand");
    expect(await store.isTemplatePromptEdited(template.id)).toBe(true);
    expect(await repo.isTemplatePromptEdited(template.id)).toBe(true);
    expect((await repo.findTemplate(template.id))?.prompt_template).toBe("edited by hand");
  });

  it("leaves the edited mark off for migrations and unchanged text", async () => {
    const { store, template } = await fixture();

    await store.updatePromptTemplate(template.id, "original");
    expect(await store.isTemplatePromptEdited(template.id)).toBe(false);

    await store.updatePromptTemplate(template.id, "migrated", { markPromptEdited: false });
    expect((await store.findTemplate(template.id))?.prompt_template).toBe("migrated");
    expect(await store.isTemplatePromptEdited(template.id)).toBe(false);

    await store.markTemplatePromptEdited(template.id);
    expect(await store.isTemplatePromptEdited(template.id)).toBe(true);
  });

  it("ignores an unknown template id", async () => {
    const { store } = await fixture();

    await expect(store.updatePromptTemplate("missing", "x")).resolves.toBeUndefined();
    expect(await store.isTemplatePromptEdited("missing")).toBe(false);
  });
});
