/** SPEC-FED-OWNER-CHECK: 連合の起動・注入・回答は「操作した人 = 拠点の持ち主」のときだけ。 本社と拠点の両側で照合する。 */
import { describe, expect, it } from "vitest";
import { bindInputAuthority, parseOwnerPrincipal } from "../staff/owner-principal.js";
import { checkHqSiteActor, checkSiteActor, isRemoteCommandExpired, REMOTE_COMMAND_CLOCK_SKEW_SEC, REMOTE_COMMAND_TTL_SEC, hqSiteRouteDenialMessage, siteActorDenialMessage, siteOwnerIdsOf } from "./site-actor.js";
import { parseFederationFrame, serializeFederationFrame } from "./protocol.js";

const OWNER = "333333333333333333";
const TRUSTED = "444444444444444444";
const OTHER = "555555555555555555";
const principal = parseOwnerPrincipal({ ownerDiscordIds: OWNER, ownerSlackIds: "U0OWNER1", trustedDiscordIds: TRUSTED });
const resolver = bindInputAuthority(principal);

describe("site-side check", () => {
  it("accepts only the site owner", () => {
    expect(checkSiteActor(resolver, { platform: "discord", user_id: OWNER }, OWNER)).toEqual({ ok: true });
    // 当面、 拠点が受け付ける操作者は Discord だけ (高 3)。
    expect(checkSiteActor(resolver, { platform: "slack", user_id: "U0OWNER1" }, "U0OWNER1")).toEqual({ ok: false, reason: "unsupported_platform" });
    expect(checkSiteActor(resolver, { platform: "discord", user_id: OTHER }, OTHER)).toEqual({ ok: false, reason: "not_site_owner" });
    // 許した相手 (trusted) も起動・注入・回答はできない。
    expect(checkSiteActor(resolver, { platform: "discord", user_id: TRUSTED }, TRUSTED)).toEqual({ ok: false, reason: "not_site_owner" });
  });

  it("fails closed without actor (old HQ), without resolver, or when actor and author disagree", () => {
    expect(checkSiteActor(resolver, undefined, OWNER)).toEqual({ ok: false, reason: "actor_missing" });
    expect(checkSiteActor(undefined, { platform: "discord", user_id: OWNER }, OWNER)).toEqual({ ok: false, reason: "not_site_owner" });
    expect(checkSiteActor(resolver, { platform: "discord", user_id: OWNER }, OTHER)).toEqual({ ok: false, reason: "actor_mismatch" });
  });

  it("does not name ids in the denial text", () => {
    for (const reason of ["actor_missing", "actor_mismatch", "not_site_owner", "site_owner_unknown"] as const) {
      expect(siteActorDenialMessage(reason, "起動")).not.toMatch(/\d{5,}/);
      expect(hqSiteRouteDenialMessage(reason, "site-a", "起動")).not.toMatch(/\d{5,}/);
    }
  });
});

describe("command expiry", () => {
  it("refuses missing, past, and too-far-future expiry (再レビュー 低)", () => {
    expect(isRemoteCommandExpired(undefined, 1_000)).toBe(true);
    expect(isRemoteCommandExpired(999, 1_000)).toBe(true);
    expect(isRemoteCommandExpired(1_000 + REMOTE_COMMAND_TTL_SEC, 1_000)).toBe(false);
    expect(isRemoteCommandExpired(1_000 + REMOTE_COMMAND_TTL_SEC + REMOTE_COMMAND_CLOCK_SKEW_SEC, 1_000)).toBe(false);
    expect(isRemoteCommandExpired(1_001 + REMOTE_COMMAND_TTL_SEC + REMOTE_COMMAND_CLOCK_SKEW_SEC, 1_000)).toBe(true);
  });
});

describe("HQ-side check", () => {
  const declared = siteOwnerIdsOf(principal);

  it("declares only Discord owners (not trusted inputs, not other platforms) in hello (中 11)", () => {
    expect(declared).toEqual([{ platform: "discord", user_id: OWNER }]);
  });

  it("routes only when the actor is a declared site owner", () => {
    expect(checkHqSiteActor(declared, { platform: "discord", user_id: OWNER })).toEqual({ ok: true });
    expect(checkHqSiteActor(declared, { platform: "discord", user_id: OTHER })).toEqual({ ok: false, reason: "not_site_owner" });
    expect(checkHqSiteActor(declared, null)).toEqual({ ok: false, reason: "actor_missing" });
  });

  it("does not route to a site that declared no owner (old site, or HQ restarted before the site said hello)", () => {
    expect(checkHqSiteActor(null, { platform: "discord", user_id: OWNER })).toEqual({ ok: false, reason: "site_owner_unknown" });
    expect(checkHqSiteActor([], { platform: "discord", user_id: OWNER })).toEqual({ ok: false, reason: "site_owner_unknown" });
  });

  it("carries owner_ids in hello and old HQs ignore it (passthrough)", () => {
    const parsed = parseFederationFrame(serializeFederationFrame({ type: "hello", site_id: "site-a", token: "t", owner_ids: declared }));
    expect(parsed.ok && parsed.frame.type === "hello" && parsed.frame.owner_ids).toEqual(declared);
    const legacy = parseFederationFrame(serializeFederationFrame({ type: "hello", site_id: "site-a", token: "t" }));
    expect(legacy.ok && legacy.frame.type === "hello" && legacy.frame.owner_ids).toBeUndefined();
  });
});
