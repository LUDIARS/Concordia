import { describe, expect, it } from "vitest";
import { resolveInstructor } from "./instructor.js";

const resolver = (_platform: "discord" | "slack", userId: string) => (userId === "111111" ? "owner" as const : "other" as const);

describe("注入の指示者", () => {
  it("resolves chat sources by the authenticated speaker ID, not by labels", () => {
    expect(resolveInstructor("discord:111111:chan:msg", resolver)).toEqual({ origin: "chat", authority: "owner", platform: "discord", userId: "111111" });
    expect(resolveInstructor("slack:U2:1.2", resolver)).toMatchObject({ origin: "chat", authority: "other", userId: "U2" });
  });

  it("treats every chat speaker as other when the resolver is not wired", () => {
    expect(resolveInstructor("discord:111111:chan:msg", undefined).authority).toBe("other");
  });

  it("counts WebUI / terminal input as the owner's instruction and Cc automation as nobody's", () => {
    expect(resolveInstructor(null, resolver)).toMatchObject({ origin: "local", authority: "owner" });
    expect(resolveInstructor("web", resolver)).toMatchObject({ origin: "local", authority: "owner" });
    expect(resolveInstructor("auto:session-end", resolver)).toMatchObject({ origin: "automation", authority: null });
  });
});
