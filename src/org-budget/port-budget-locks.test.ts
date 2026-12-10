import { describe, expect, it } from "vitest";

import type { DbParams, DbTransaction } from "../db/port/types.js";
import { lockBudgetTiers, RECONCILE_LOCK_KEY, tierLockKey } from "./port-budget-locks.js";

/** Postgres のトランザクションの代わり (取ったロックの鍵を覚える)。 */
function recordingTx(): DbTransaction & { keys: string[] } {
  const keys: string[] = [];
  return {
    kind: "postgres",
    mode: "write",
    keys,
    async query<T>(_sql: string, params: DbParams = []) {
      keys.push(String(params[0]));
      return [] as T[];
    },
    async exec() {
      return { changes: 0 };
    },
  };
}

describe("organization key budget tier locks", () => {
  it("prefixes tier keys so they cannot collide with other Concordia locks", () => {
    expect(tierLockKey("company:a")).toBe("org-budget:tier:company:a");
  });

  it("locks the tiers and the extra keys once each, in ascending order", async () => {
    const tx = recordingTx();
    await lockBudgetTiers(tx, ["person:p", "org:claude", "company:a", "person:p"], [RECONCILE_LOCK_KEY]);
    expect(tx.keys).toEqual([
      "concordia:org-budget:reconcile",
      "concordia:org-budget:tier:company:a",
      "concordia:org-budget:tier:org:claude",
      "concordia:org-budget:tier:person:p",
    ]);
  });

  it("takes the same order whatever order the caller names the tiers in", async () => {
    const forward = recordingTx();
    const backward = recordingTx();
    await lockBudgetTiers(forward, ["company:a", "person:b", "org:openai"]);
    await lockBudgetTiers(backward, ["org:openai", "person:b", "company:a"]);
    expect(backward.keys).toEqual(forward.keys);
  });
});
