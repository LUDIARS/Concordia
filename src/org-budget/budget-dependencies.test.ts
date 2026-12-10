import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { describe, expect, it } from "vitest";

const DIR = fileURLToPath(new URL(".", import.meta.url));
const sources = readdirSync(DIR)
  .filter((name) => name.endsWith(".ts") && !name.endsWith(".test.ts"))
  .map((name) => ({ name, text: readFileSync(join(DIR, name), "utf8") }));

/** 判定の純関数 (B2)。 I/O・env・DB に触れない。 */
const PURE = new Set([
  "budget-amount.ts", "budget-tier.ts", "budget-period.ts", "budget-defaults.ts", "budget-limits.ts", "budget-config-validation.ts",
  "budget-estimate.ts", "budget-settlement.ts", "budget-admission.ts", "budget-refusal.ts", "budget-thresholds.ts", "budget-usage-cells.ts",
]);

describe("org-budget の依存 (spec §8.1 の 1)", () => {
  it("CLI のログ・個人契約の使用量を読む部品を import しない (CC-OKB-INV-01)", () => {
    for (const { name, text } of sources) {
      expect(text, name).not.toMatch(/log-usage|usage-timeline|personal-budget|usage-budget/);
    }
  });

  it("DB に触れるのは非同期の DB の口の上の adapter (port-*.ts) だけで、 better-sqlite3 は誰も使わない。 鍵は env の引数から取り出し、 process.env を直接読まない", () => {
    for (const { name, text } of sources) {
      expect(text, name).not.toMatch(/better-sqlite3/);
      if (name.startsWith("port-")) continue;
      expect(text, name).not.toMatch(/from "\.\.\/db\//);
    }
    for (const { name, text } of sources) expect(text, name).not.toMatch(/process\.env/);
  });

  it("判定の純関数は I/O・env・DB・時計に触れない", () => {
    for (const name of PURE) {
      const source = sources.find((entry) => entry.name === name);
      expect(source, name).toBeDefined();
      expect(source!.text, name).not.toMatch(/from "node:(fs|net|http|https|child_process)"|better-sqlite3|process\.env|Date\.now\(|Math\.random\(/);
    }
  });
});
