import { describe, expect, it } from "vitest";
import { approvalAccepted, resolveConfirmOperator, separateApproverFromEnv } from "./confirm-approval-policy.js";

const missing = { allowed: false, reason: "missing" } as const;

describe("resolveConfirmOperator", () => {
  it("Bot の要求は Discord の利用者、 管理トークンの要求は admin-token になる", () => {
    expect(resolveConfirmOperator({ claimed: "discord:123", internalVerified: true, adminToken: missing }))
      .toEqual({ allowed: true, principal: "discord:123" });
    expect(resolveConfirmOperator({ claimed: "discord:123", internalVerified: false, adminToken: { allowed: true } }))
      .toEqual({ allowed: true, principal: "admin-token" });
  });

  it("確かめられない要求は、 名乗りによらず断る", () => {
    expect(resolveConfirmOperator({ claimed: "discord:123", internalVerified: false, adminToken: missing })).toEqual(missing);
    expect(resolveConfirmOperator({ claimed: "someone", internalVerified: true, adminToken: missing })).toEqual(missing);
    expect(resolveConfirmOperator({ claimed: null, internalVerified: true, adminToken: missing })).toEqual(missing);
  });
});

describe("approvalAccepted", () => {
  it("既定では、 始めた人がそのまま OK を出せる", () => {
    expect(approvalAccepted(["admin-token"], "admin-token", false)).toBe(true);
    expect(approvalAccepted(["discord:1"], "discord:1", false)).toBe(true);
  });

  it("分ける形では、 始めた人が 1 人に定まり、 別の人が OK を出すときだけ受ける", () => {
    expect(approvalAccepted(["discord:1", "discord:1"], "discord:2", true)).toBe(true);
    expect(approvalAccepted(["discord:1"], "admin-token", true)).toBe(true);
    expect(approvalAccepted(["discord:1"], "discord:1", true)).toBe(false);
    expect(approvalAccepted(["admin-token"], "admin-token", true)).toBe(false);
    expect(approvalAccepted(["discord:1", "discord:2"], "discord:3", true)).toBe(false);
    expect(approvalAccepted([null], "discord:3", true)).toBe(false);
  });

  it("設定が無ければ 1 人で両方、 読めない値なら別の人が必要になる", () => {
    const read = (value?: string) => separateApproverFromEnv(value === undefined ? {} : { CONCORDIA_CONFIRM_SEPARATE_APPROVER: value });
    expect([read(), read(""), read("0"), read("1"), read("yes")]).toEqual([false, false, false, true, true]);
  });
});
