import { describe, expect, it } from "vitest";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import { FEDERATION_LAUNCH_VIA, isFederationLaunch, readLaunchActor, resolveLaunchOrigin } from "./launch-actor.js";

const authority: InputAuthorityResolver = (platform, userId) =>
  (platform === "discord" && userId === "111111111") || (platform === "slack" && userId === "U0OWNER") ? "owner" : "other";

describe("resolveLaunchOrigin (spec/feature/personal-contract-auto-stop.md)", () => {
  const none = { federation: false, adminTokenVerified: false, actor: null, authority };

  it("行為者が分からない要求は self-automation (ルートは自分で self を付けない)", () => {
    expect(resolveLaunchOrigin(none)).toBe("self-automation");
  });

  it("管理トークンが一致した要求 (WebUI の持ち主の操作) は self", () => {
    expect(resolveLaunchOrigin({ ...none, adminTokenVerified: true })).toBe("self");
  });

  it("行為者を持ち主の判定で引き直し、持ち主だけ self。持ち主でない人は other", () => {
    expect(resolveLaunchOrigin({ ...none, actor: { platform: "discord", userId: "111111111" } })).toBe("self");
    expect(resolveLaunchOrigin({ ...none, actor: { platform: "slack", userId: "U0OWNER" } })).toBe("self");
    expect(resolveLaunchOrigin({ ...none, actor: { platform: "discord", userId: "222222222" } })).toBe("other");
    expect(resolveLaunchOrigin({ ...none, actor: { platform: "discord", userId: "111111111" }, authority: undefined })).toBe("other");
  });

  it("リモート呼び出し元トークン (本人のリモート MCP) が一致した要求は self。省略・false は証拠にならない", () => {
    expect(resolveLaunchOrigin({ ...none, remoteCallerVerified: true })).toBe("self");
    expect(resolveLaunchOrigin({ ...none, remoteCallerVerified: false })).toBe("self-automation");
    expect(resolveLaunchOrigin({ ...none, federation: true, remoteCallerVerified: true })).toBe("other");
  });

  it("連合の拠点の起動は、ほかの証拠があっても other", () => {
    expect(resolveLaunchOrigin({ ...none, federation: true, adminTokenVerified: true })).toBe("other");
    expect(resolveLaunchOrigin({ ...none, federation: true, actor: { platform: "discord", userId: "111111111" } })).toBe("other");
    expect(resolveLaunchOrigin({ ...none, federation: true, ownerTicketId: "ot_550e8400-e29b-41d4-a716-446655440000" })).toBe("other");
  });

  it("受け入れ条件 4: 有効な本人の券 ID (ownerTicketId) は self になり、空・null・未指定・不正形式では self にならず既存判定を変えない", () => {
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: "ot_550e8400-e29b-41d4-a716-446655440000" })).toBe("self");
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: null })).toBe("self-automation");
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: undefined })).toBe("self-automation");
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: "" })).toBe("self-automation");
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: "   " })).toBe("self-automation");
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: "forged-not-a-ticket" })).toBe("self-automation");
    // 券 ID が無くても既存の行為者判定はそのまま動く
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: null, actor: { platform: "discord", userId: "111111111" } })).toBe("self");
    expect(resolveLaunchOrigin({ ...none, ownerTicketId: null, actor: { platform: "discord", userId: "222222222" } })).toBe("other");
  });
});

describe("readLaunchActor / isFederationLaunch", () => {
  it("Discord・Slack の ID を形式を確かめて読む", () => {
    expect(readLaunchActor({ requester_discord_user_id: "111111111" })).toEqual({ platform: "discord", userId: "111111111" });
    expect(readLaunchActor({ requester_slack_user_id: "U0OWNER" })).toEqual({ platform: "slack", userId: "U0OWNER" });
    expect(readLaunchActor({ requester_discord_user_id: "not-an-id" })).toBeNull();
    expect(readLaunchActor({})).toBeNull();
    expect(readLaunchActor(null)).toBeNull();
  });

  it("連合の印を読む", () => {
    expect(isFederationLaunch({ launch_via: FEDERATION_LAUNCH_VIA })).toBe(true);
    expect(isFederationLaunch({ launch_via: "web" })).toBe(false);
    expect(isFederationLaunch(null)).toBe(false);
  });
});
