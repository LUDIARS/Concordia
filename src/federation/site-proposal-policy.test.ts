import { describe, expect, it } from "vitest";
import { parseFederationFrame, serializeFederationFrame } from "./protocol.js";
import {
  buildProposalOfferFrame,
  buildProposalStatusFrame,
  evaluateSiteExecutionTarget,
  formatSiteTarget,
  parseSiteTarget,
} from "./site-proposal-policy.js";

const HQ_OWNER = [{ platform: "discord" as const, user_id: "905235114026467350" }];
const OTHER_OWNER = [{ platform: "discord" as const, user_id: "111111111111111111" }];

describe("site-proposal-policy (段 8 純関数契約)", () => {
  it("parseSiteTarget / formatSiteTarget は有効な site:<site_id> のみを受理する", () => {
    expect(formatSiteTarget("site-a")).toBe("site:site-a");
    expect(parseSiteTarget("site:site-a")).toBe("site-a");
    expect(parseSiteTarget("hq-pc")).toBeNull();
    expect(parseSiteTarget("site:UPPER")).toBeNull();
    expect(parseSiteTarget("site:a")).toBeNull();
  });

  it("evaluateSiteExecutionTarget (C-2401): active かつ接続中かつ持ち主一致の拠点のみ selectable=true", () => {
    const activeSite = { site_id: "site-a", name: "拠点A", status: "active" };

    expect(
      evaluateSiteExecutionTarget({
        site: activeSite,
        connected: true,
        hqOwners: HQ_OWNER,
        siteOwners: HQ_OWNER,
      }),
    ).toEqual({
      target: "site:site-a",
      kind: "site",
      label: "拠点A (site-a)",
      site_id: "site-a",
      selectable: true,
      reason: null,
    });

    // 失効済み拠点
    expect(
      evaluateSiteExecutionTarget({
        site: { ...activeSite, status: "revoked" },
        connected: true,
        hqOwners: HQ_OWNER,
        siteOwners: HQ_OWNER,
      }),
    ).toMatchObject({ selectable: false, reason: "site_inactive" });

    // 未接続拠点
    expect(
      evaluateSiteExecutionTarget({
        site: activeSite,
        connected: false,
        hqOwners: HQ_OWNER,
        siteOwners: HQ_OWNER,
      }),
    ).toMatchObject({ selectable: false, reason: "site_disconnected" });

    // 本社持ち主未設定 (fail-closed)
    expect(
      evaluateSiteExecutionTarget({
        site: activeSite,
        connected: true,
        hqOwners: [],
        siteOwners: HQ_OWNER,
      }),
    ).toMatchObject({ selectable: false, reason: "hq_owner_unknown" });

    // 拠点持ち主未宣言
    expect(
      evaluateSiteExecutionTarget({
        site: activeSite,
        connected: true,
        hqOwners: HQ_OWNER,
        siteOwners: null,
      }),
    ).toMatchObject({ selectable: false, reason: "site_owner_unknown" });

    // 持ち主不一致
    expect(
      evaluateSiteExecutionTarget({
        site: activeSite,
        connected: true,
        hqOwners: HQ_OWNER,
        siteOwners: OTHER_OWNER,
      }),
    ).toMatchObject({ selectable: false, reason: "owner_mismatch" });

    // 拠点に別人の持ち主が混ざる場合も不一致扱い (fail-closed)
    expect(
      evaluateSiteExecutionTarget({
        site: activeSite,
        connected: true,
        hqOwners: HQ_OWNER,
        siteOwners: [...HQ_OWNER, ...OTHER_OWNER],
      }),
    ).toMatchObject({ selectable: false, reason: "owner_mismatch" });
  });

  it("buildProposalOfferFrame (C-2402): 本社の券・起動指令・cwd を一切含めず、protocol で往復できる", () => {
    const offer = buildProposalOfferFrame({
      hqProposalId: "lp_hq_1",
      kind: "kaizen-fix",
      project: "Concordia",
      title: "拠点で直す提案",
      body: "修正方針の本文",
      taskReference: "actio:123",
      originRef: "kaizen-run-1",
      issuer: "kaizen",
      suggestedStages: ["design", "implement"],
      suggestedCommander: "neon",
      note: "拠点で承認してから実行",
      expiresAt: 1_800_000_000_000,
    });

    expect(offer).not.toHaveProperty("ticket_id");
    expect(offer).not.toHaveProperty("owner_ticket");
    expect(offer).not.toHaveProperty("launch_origin");
    expect(offer).not.toHaveProperty("cwd");

    const parsed = parseFederationFrame(serializeFederationFrame(offer));
    expect(parsed.ok).toBe(true);
    if (parsed.ok) {
      expect(parsed.frame.type).toBe("proposal-offer");
    }
  });

  it("buildProposalStatusFrame: 状態と伏せ字済み理由のみを載せ、秘密値を漏らさない", () => {
    const fakeSecret = ["ghp", "_", "A1B2C3D4E5F6G7H8I9J0K1L2M3N4O5P6Q7R8"].join("");
    const frame = buildProposalStatusFrame({
      hqProposalId: "lp_hq_1",
      siteProposalId: "lp_site_1",
      state: "launch_failed",
      error: `spawn failed with token ${fakeSecret}`,
      dismissReason: null,
      updatedAt: 1_800_000_010_000,
    });

    expect(frame.type).toBe("proposal-status");
    expect(frame.error).not.toContain(fakeSecret);
    const parsed = parseFederationFrame(serializeFederationFrame(frame));
    expect(parsed.ok).toBe(true);
  });
});
