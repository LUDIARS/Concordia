import { describe, expect, it, vi } from "vitest";
import {
  OWNER_REQUEST_FORWARDED_REPLY,
  OWNER_REQUEST_UNDELIVERED_REPLY,
  deliverOwnerRequestNotice,
  formatOwnerRequestNotice,
  ownerRequestReply,
} from "./owner-request-notice.js";

const notice = {
  platform: "discord" as const,
  requesterId: "100000000000000003",
  action: "Session フォーラムでの起動",
  whereId: "200000000000000001",
  detail: "README を直して\n@everyone",
};

describe("formatOwnerRequestNotice", () => {
  it("names the requester, the place and quotes the request as data", () => {
    const text = formatOwnerRequestNotice(notice);
    expect(text).toContain("<@100000000000000003>");
    expect(text).toContain("「Session フォーラムでの起動」");
    expect(text).toContain("<#200000000000000001>");
    expect(text).toContain("> README を直して\n> @everyone");
    expect(text).toContain("持ち主が決めて");
  });

  it("truncates a long request", () => {
    const text = formatOwnerRequestNotice({ ...notice, detail: "x".repeat(2000) });
    expect(text.length).toBeLessThan(800);
  });
});

describe("deliverOwnerRequestNotice", () => {
  const log = { warn: vi.fn() };

  it("sends to every owner and reports delivery when at least one got it", async () => {
    const send = vi.fn(async (ownerId: string) => {
      if (ownerId === "bad") throw new Error("dm closed");
    });
    expect(await deliverOwnerRequestNotice({ ownerIds: ["bad", "good"], send, log }, notice)).toBe(true);
    expect(send).toHaveBeenCalledTimes(2);
  });

  it("reports no delivery when no owner is configured or every send fails", async () => {
    const send = vi.fn(async () => { throw new Error("down"); });
    expect(await deliverOwnerRequestNotice({ ownerIds: [], send, log }, notice)).toBe(false);
    expect(send).not.toHaveBeenCalled();
    expect(await deliverOwnerRequestNotice({ ownerIds: ["a"], send, log }, notice)).toBe(false);
  });

  it("only claims to have told the owner when the notice was delivered", () => {
    expect(ownerRequestReply(true)).toBe(OWNER_REQUEST_FORWARDED_REPLY);
    expect(ownerRequestReply(false)).toBe(OWNER_REQUEST_UNDELIVERED_REPLY);
  });
});
