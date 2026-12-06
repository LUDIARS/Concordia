import { describe, expect, it } from "vitest";
import { decideConversationInput, inputAuthorityOf, parseHoldCommand, readSessionAccount } from "./hold-policy.js";

describe("会話の保留の判定", () => {
  it("delivers the owner, holds other, and passes trusted only for separate-account sessions (D8)", () => {
    expect(decideConversationInput({ authority: "owner", account: "personal" })).toBe("deliver");
    expect(decideConversationInput({ authority: "owner", account: "separate" })).toBe("deliver");
    expect(decideConversationInput({ authority: "trusted", account: "personal" })).toBe("hold");
    expect(decideConversationInput({ authority: "trusted", account: "separate" })).toBe("deliver");
    expect(decideConversationInput({ authority: "other", account: "personal" })).toBe("hold");
    expect(decideConversationInput({ authority: "other", account: "separate" })).toBe("hold");
  });

  it("reads the account marker and falls back to personal", () => {
    expect(readSessionAccount(JSON.stringify({ account: "separate" }))).toBe("separate");
    expect(readSessionAccount(JSON.stringify({ account: "personal" }))).toBe("personal");
    expect(readSessionAccount(JSON.stringify({ account: "SEPARATE" }))).toBe("personal");
    expect(readSessionAccount(JSON.stringify({}))).toBe("personal");
    expect(readSessionAccount("{broken")).toBe("personal");
    expect(readSessionAccount(null)).toBe("personal");
  });

  it("treats an unwired resolver as other", () => {
    expect(inputAuthorityOf(undefined, "discord", "1")).toBe("other");
    expect(inputAuthorityOf(() => "owner", "slack", "U1")).toBe("owner");
  });

  it("recognizes only a bare 採用 / 破棄 reply", () => {
    expect(parseHoldCommand(" 採用 ")).toBe("adopt");
    expect(parseHoldCommand("採用。")).toBe("adopt");
    expect(parseHoldCommand("破棄!")).toBe("discard");
    expect(parseHoldCommand("採用して調べて")).toBeNull();
    expect(parseHoldCommand("不採用")).toBeNull();
  });
});
