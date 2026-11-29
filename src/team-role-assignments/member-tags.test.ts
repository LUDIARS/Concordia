import { describe, expect, it } from "vitest";
import { matchMemberTag } from "./member-tags.js";

const tags = { Alpha: ["ClickerA", "clicker_a"], Beta: ["ClickerB"] };

describe("team member tags", () => {
  it("matches a normalized substring, allowing several markers for the same role", () => {
    expect(matchMemberTag({ username: "unused", nickname: "企画 ＣＬＩＣＫＥＲ－ _・Ａ 係" }, tags, "Alpha")).toBe("matched");
  });

  it("prefers nickname, then global name, then username", () => {
    expect(matchMemberTag({ nickname: "other", globalName: "ClickerA", username: "ClickerA" }, tags, "Alpha")).toBe("unmatched");
    expect(matchMemberTag({ nickname: null, globalName: "ClickerA", username: "ClickerB" }, tags, "Alpha")).toBe("matched");
    expect(matchMemberTag({ globalName: null, username: "ClickerB" }, tags, "Beta")).toBe("matched");
  });

  it("excludes ambiguous matches for both affected roles", () => {
    const member = { username: "ClickerA / ClickerB" };
    expect(matchMemberTag(member, tags, "Alpha")).toBe("ambiguous");
    expect(matchMemberTag(member, tags, "Beta")).toBe("ambiguous");
    expect(matchMemberTag(member, tags, "Other")).toBe("unmatched");
  });

  it("ignores absent and separator-only markers", () => {
    expect(matchMemberTag({ username: "Alice" }, tags, "Alpha")).toBe("unmatched");
    expect(matchMemberTag({ username: "Alice" }, { Alpha: [" －・_"] }, "Alpha")).toBe("unmatched");
    expect(matchMemberTag({ username: "Alice" }, {}, "Alpha")).toBe("unmatched");
  });
});
