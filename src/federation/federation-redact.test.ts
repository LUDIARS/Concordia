import { describe, expect, it } from "vitest";
import { maskWorkspacePath, redactFederationText } from "./federation-redact.js";

describe("redactFederationText (中 9)", () => {
  it("redacts private keys, cloud keys, JWTs, Discord webhooks/tokens and connection string credentials", () => {
    // 秘密の形の文字列はソースに字面で書かず、 実行時に組み立てる (流出検査に掛からないように)。
    const dashes = "-".repeat(5);
    const pem = (kind: string, tail: string) => `${dashes}BEGIN ${kind} ${"PRIVATE"} KEY${dashes}\n${tail}`;
    const samples = [
      `${pem("RSA", "MIIE" + "x".repeat(12))}\n${dashes}END RSA ${"PRIVATE"} KEY${dashes}`,
      pem("OPENSSH", "truncated"),
      "AK" + "IA" + "X".repeat(16),
      "AI" + "za" + "A".repeat(35),
      ["ey" + "J" + "x".repeat(10), "ey" + "J" + "y".repeat(10), "z".repeat(12)].join("."),
      ["https://discord.com/api", "web" + "hooks", "1".repeat(18), "fixture_value"].join("/"),
      `M${"A".repeat(25)}.${"B".repeat(6)}.${"C".repeat(30)}`,
      `postgres://admin:${"fixture-pass"}@db.example.invalid:5432/app`,
    ];
    for (const sample of samples) {
      const redacted = redactFederationText(`value: ${sample}`);
      expect(redacted, sample).toContain("[REDACTED");
    }
    expect(redactFederationText(`postgres://admin:${"fixture-pass"}@db.example.invalid/app`)).not.toContain("fixture-pass");
  });

  it("keeps ordinary text", () => {
    expect(redactFederationText("src/federation/runtime.ts の 120 行目")).toBe("src/federation/runtime.ts の 120 行目");
  });

  it("replaces the workspace path in both separator styles", () => {
    expect(maskWorkspacePath("C:\\work\\repo\\src\\a.ts と C:/work/repo/b.ts", "C:\\work\\repo")).toBe("<workspace>\\src\\a.ts と <workspace>/b.ts");
    expect(maskWorkspacePath("no path", null)).toBe("no path");
  });

  it("ignores case and also masks the JSON-escaped form (再レビュー 低)", () => {
    expect(maskWorkspacePath("c:\\WORK\\Repo\\a.ts", "C:\\work\\repo")).toBe("<workspace>\\a.ts");
    expect(maskWorkspacePath('{"path":"C:\\\\work\\\\repo\\\\a.ts"}', "C:\\work\\repo")).toBe('{"path":"<workspace>\\\\a.ts"}');
    expect(maskWorkspacePath("/site/Cc/x と /SITE/cc", "/site/Cc")).toBe("<workspace>/x と <workspace>");
  });
});
