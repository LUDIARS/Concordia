import { describe, expect, it } from "vitest";
import { qaActorRefusal, type QaActorInput } from "./qa-actor.js";

const OWNER = "111111111111";
const base: QaActorInput = {
  adminToken: null,
  adminActorToken: "admin",
  internalToken: null,
  internalActorToken: "internal",
  targetRunsOnPersonalContract: true,
  actor: null,
  authority: (platform, userId) => (platform === "discord" && userId === OWNER ? "owner" : "other"),
};

describe("qaActorRefusal", () => {
  it("accepts the WebUI with the admin token, and asks for it when missing", () => {
    expect(qaActorRefusal({ ...base, adminToken: "admin" })).toBeNull();
    expect(qaActorRefusal(base)).toEqual({ status: 401, error: "admin_token_required" });
    expect(qaActorRefusal({ ...base, adminToken: "wrong" })).toEqual({ status: 403, error: "admin_token_mismatch" });
    expect(qaActorRefusal({ ...base, adminToken: "admin", adminActorToken: null })).toEqual({ status: 403, error: "admin_token_not_configured" });
  });

  it("accepts a Bot only for the owner on a personal-contract session", () => {
    const bot = { ...base, internalToken: "internal" };
    expect(qaActorRefusal({ ...bot, actor: { platform: "discord", user_id: OWNER } })).toBeNull();
    expect(qaActorRefusal({ ...bot, actor: { platform: "discord", user_id: "222222222222" } })).toEqual({ status: 403, error: "personal_contract_actor_not_owner" });
    expect(qaActorRefusal(bot)).toEqual({ status: 403, error: "personal_contract_actor_required" });
    expect(qaActorRefusal({ ...bot, authority: undefined, actor: { platform: "discord", user_id: OWNER } })).toEqual({ status: 403, error: "personal_contract_actor_not_owner" });
    expect(qaActorRefusal({ ...base, internalToken: "wrong", actor: { platform: "discord", user_id: OWNER } })).toEqual({ status: 403, error: "internal_actor_token_required" });
  });

  it("does not ask who pressed for sessions that are not on the personal contract", () => {
    expect(qaActorRefusal({ ...base, internalToken: "internal", targetRunsOnPersonalContract: false })).toBeNull();
    expect(qaActorRefusal({ ...base, targetRunsOnPersonalContract: false })).toEqual({ status: 401, error: "admin_token_required" });
  });
});
