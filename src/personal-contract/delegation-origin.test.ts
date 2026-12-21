import { describe, expect, it } from "vitest";
import { isOwnerPersonalSession, resolveDelegationOrigin } from "./delegation-origin.js";

const meta = (value: Record<string, unknown>) => JSON.stringify(value);

describe("resolveDelegationOrigin (個人の依頼の委託)", () => {
  it("持ち主本人が開いたセッション (起点の記録なし) からの委託は self", () => {
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: meta({ work_mode: "x" }) })).toBe("self");
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: null })).toBe("self");
  });

  it("持ち主本人の起動 (launch_origin=self) の親からの委託は self", () => {
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: undefined, parentMetadata: meta({ launch_origin: "self" }) })).toBe("self");
  });

  it("親が無い委託は self-automation のまま", () => {
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: undefined })).toBe("self-automation");
  });

  it("無人起動・他人起点の親からの委託は self-automation", () => {
    for (const origin of ["self-automation", "other"]) {
      expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: meta({ launch_origin: origin }) })).toBe("self-automation");
    }
  });

  it("子会社・相談 API・別アカウントの親や子会社を名乗る委託は self にしない", () => {
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: "sub-1", parentMetadata: null })).toBe("self-automation");
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: meta({ subsidiary_id: "sub-1" }) })).toBe("self-automation");
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: meta({ consult_api: { vendor: "x" } }) })).toBe("self-automation");
    expect(resolveDelegationOrigin({ requestOrigin: "self-automation", subsidiaryId: null, parentMetadata: meta({ account: "separate" }) })).toBe("self-automation");
  });

  it("要求そのものの起点が self / other なら親によらずそれに従う", () => {
    expect(resolveDelegationOrigin({ requestOrigin: "self", subsidiaryId: null, parentMetadata: undefined })).toBe("self");
    expect(resolveDelegationOrigin({ requestOrigin: "other", subsidiaryId: null, parentMetadata: meta({ launch_origin: "self" }) })).toBe("other");
  });

  it("読めない metadata は持ち主本人のセッションと見なさない (fail-closed)", () => {
    expect(isOwnerPersonalSession("{broken")).toBe(false);
    expect(isOwnerPersonalSession("[]")).toBe(false);
  });

  it("requireExplicitSelf=true のときは launch_origin 記録なしセッションを本人扱いしない", () => {
    expect(isOwnerPersonalSession(null, { requireExplicitSelf: true })).toBe(false);
    expect(isOwnerPersonalSession("", { requireExplicitSelf: true })).toBe(false);
    expect(isOwnerPersonalSession(meta({ work_mode: "x" }), { requireExplicitSelf: true })).toBe(false);
    expect(isOwnerPersonalSession(meta({ launch_origin: "self" }), { requireExplicitSelf: true })).toBe(true);
    expect(isOwnerPersonalSession(meta({ launch_origin: "self", owner_stamp_verified: true }), { requireExplicitSelf: true })).toBe(true);
    expect(isOwnerPersonalSession(meta({ launch_origin: "self-automation" }), { requireExplicitSelf: true })).toBe(false);
    expect(isOwnerPersonalSession(meta({ launch_origin: "self", subsidiary_id: "sub-1" }), { requireExplicitSelf: true })).toBe(false);
    expect(isOwnerPersonalSession(meta({ launch_origin: "self", account: "separate" }), { requireExplicitSelf: true })).toBe(false);
  });

  it("enforceSessionSecret=true のときは秘密一致と明示 launch_origin=self の両方が必須", () => {
    const explicitSelf = meta({ launch_origin: "self", owner_stamp_verified: true });
    // 秘密未検証・不一致は self-automation
    expect(resolveDelegationOrigin({
      requestOrigin: "self-automation",
      subsidiaryId: null,
      parentMetadata: explicitSelf,
      enforceSessionSecret: true,
      parentSecretVerified: false,
    })).toBe("self-automation");
    // 秘密一致でも launch_origin 記録なしは self-automation
    expect(resolveDelegationOrigin({
      requestOrigin: "self-automation",
      subsidiaryId: null,
      parentMetadata: null,
      enforceSessionSecret: true,
      parentSecretVerified: true,
    })).toBe("self-automation");
    expect(resolveDelegationOrigin({
      requestOrigin: "self-automation",
      subsidiaryId: null,
      parentMetadata: meta({}),
      enforceSessionSecret: true,
      parentSecretVerified: true,
    })).toBe("self-automation");
    // 秘密一致かつ明示 launch_origin=self なら self
    expect(resolveDelegationOrigin({
      requestOrigin: "self-automation",
      subsidiaryId: null,
      parentMetadata: explicitSelf,
      enforceSessionSecret: true,
      parentSecretVerified: true,
    })).toBe("self");
    // 要求自体が self (管理トークン等) なら親秘密によらず self
    expect(resolveDelegationOrigin({
      requestOrigin: "self",
      subsidiaryId: null,
      parentMetadata: undefined,
      enforceSessionSecret: true,
      parentSecretVerified: false,
    })).toBe("self");
  });
});
