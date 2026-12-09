import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { describe, expect, it } from "vitest";

const SRC = fileURLToPath(new URL("..", import.meta.url));

function sources(dir: string): Array<{ name: string; text: string }> {
  return readdirSync(join(SRC, dir))
    .filter((name) => name.endsWith(".ts") && !name.endsWith(".test.ts"))
    .map((name) => ({ name: `${dir}/${name}`, text: readFileSync(join(SRC, dir, name), "utf8") }));
}

const ONE_SHOT_RUNNERS = /claude-runner|available-text-runner|patrol-codex-runner|patrol-text-runner|org-key-one-shot-budget/;

describe("Cc 自身のワンショットと依頼者の相談を分ける (CC-OKB-INV-11、 F18 B5)", () => {
  it("相談 API (依頼者の相談に答える経路) はワンショットの起動とその予算の口を import しない", () => {
    for (const { name, text } of sources("consultation/api")) expect(text, name).not.toMatch(ONE_SHOT_RUNNERS);
  });

  it("ワンショットの予算の部品は依頼者の HMAC・相談の部品を import しない (人の段を使えない)", () => {
    const parts = sources("org-budget").filter(({ name }) => /\/(one-shot-[^/]+|org-key-one-shot-budget)\.ts$/.test(name));
    expect(parts.map(({ name }) => name).sort()).toEqual([
      "org-budget/one-shot-caller.ts", "org-budget/one-shot-plan.ts", "org-budget/one-shot-usage.ts", "org-budget/org-key-one-shot-budget.ts",
    ]);
    for (const { name, text } of parts) expect(text, name).not.toMatch(/requester-hmac|consultation\/|process\.env|better-sqlite3/);
  });

  it("組織キーのワンショットの起動は、 起動の前に予算の口を通す", () => {
    for (const name of ["rules/claude-runner.ts", "rules/patrol-codex-runner.ts"]) {
      const text = readFileSync(join(SRC, name), "utf8");
      expect(text, name).toMatch(/orgKeyOneShotBudget\(\)/);
      expect(text.indexOf("budget.begin("), name).toBeGreaterThan(0);
      expect(text.indexOf("budget.begin("), name).toBeLessThan(text.search(/child = spawn\(|execFileSeparateAccountOneShot\(launch/));
    }
  });
});
