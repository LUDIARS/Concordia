import {describe,expect,it} from "vitest";
import {makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import {DelegationRepo} from "../db/delegation-repo.js";
import {seedDelegationTemplates} from "./seed.js";

describe("standard delegation profile upgrade",()=>{
  it("preserves identity, an edited prompt and a model pin through rename and repeated seeding",async ()=>{
    const repo=new DelegationRepo(testDbPort(makeTestDb()));
    const old=await repo.createTemplate({call_name:"sol-mid",title:"Sol",target_provider:"codex",model:"gpt-5.6-sol",prompt_template:"old"});
    await repo.updateTemplate(old.id,{prompt_template:"operator-owned prompt"});
    await repo.pinTemplateModel(old.id);
    await seedDelegationTemplates(repo);
    await seedDelegationTemplates(repo);
    expect(await repo.findTemplate(old.id)).toMatchObject({call_name:"sol",model:"gpt-5.6-sol",prompt_template:"operator-owned prompt"});
    expect((await repo.findTemplateByCallName("sol-mid"))?.id).toBe(old.id);
    expect(await repo.isModelFollowing(old.id)).toBe(false);
    expect(await repo.findTemplateByCallName("sol-xhigh")).toBeNull();
  });
  it("offers role-named profiles with initial medium and adjustable effort without movable labels",async ()=>{
    const repo=new DelegationRepo(testDbPort(makeTestDb()));
    await seedDelegationTemplates(repo);
    const sol=(await repo.findTemplateByCallName("sol"))!;
    expect(JSON.parse(sol.runtime_options_json)).toEqual({model_reasoning_effort:"medium"});
    expect(sol.title).not.toMatch(/d.d/);
    expect((await repo.findTemplateByCallName("sonnet"))?.model).toBe("sonnet");
    for(const name of ["sol","sonnet","opus","fable"]) {
      const profile=(await repo.findTemplateByCallName(name))!;
      expect(profile.title).not.toContain("movable");
      expect(profile.call_name).not.toContain("movable");
      expect(profile.prompt_template).toContain("/v1/sessions/<your Concordia session id>/effort");
    }
  });
  it("keeps both identities rather than replacing an existing canonical profile on collision",async ()=>{
    const repo=new DelegationRepo(testDbPort(makeTestDb()));
    const old=await repo.createTemplate({call_name:"sol-mid",title:"old",target_provider:"codex",prompt_template:"old"});
    const current=await repo.createTemplate({call_name:"sol",title:"current",target_provider:"codex",prompt_template:"current"});
    await expect(repo.renameTemplateCallName("sol-mid","sol")).rejects.toThrow("delegation_template_name_collision");
    expect((await repo.findTemplate(old.id))?.call_name).toBe("sol-mid");
    expect((await repo.findTemplate(current.id))?.prompt_template).toBe("current");
  });
});
