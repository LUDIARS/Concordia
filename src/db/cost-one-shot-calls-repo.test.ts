import { beforeEach, describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { CostOneShotCallsRepo } from "./cost-one-shot-calls-repo.js";

let db: ReturnType<typeof makeTestDb>;
let repo: CostOneShotCallsRepo;

beforeEach(() => {
  db = makeTestDb();
  repo = new CostOneShotCallsRepo(db);
});

function insert(overrides: Partial<Parameters<CostOneShotCallsRepo["insert"]>[0]> = {}): number {
  return repo.insert({
    service: "anatomia",
    provider: "claude",
    command: "claude -p",
    prompt: "hello",
    status: "ok",
    input_tokens: 2,
    output_tokens: 554,
    cost_usd: 0.1,
    ...overrides,
  });
}

describe("CostOneShotCallsRepo / listRecent", () => {
  // prompt は 1 件で最大 1MB あり、 limit は 500 まで許す。 一覧に本文を載せると
  // 応答が数百 MB になりうるので、 本文は返さず長さだけ返す。
  it("returns the prompt length instead of the prompt body", () => {
    insert({ prompt: "a".repeat(50_000) });

    const [row] = repo.listRecent();
    expect(row).not.toHaveProperty("prompt");
    expect(row?.prompt_chars).toBe(50_000);
  });

  it("still stores the prompt body even though the listing omits it", () => {
    insert({ prompt: "secret plan" });

    const stored = db
      .prepare("SELECT prompt FROM cost_one_shot_calls ORDER BY id DESC LIMIT 1")
      .get() as { prompt: string };
    expect(stored.prompt).toBe("secret plan");
  });

  it("reports zero characters for an empty prompt", () => {
    insert({ prompt: "" });

    expect(repo.listRecent()[0]?.prompt_chars).toBe(0);
  });

  // SQLite の LENGTH() はバイト数ではなく code point 数を数える。 絵文字 1 文字を
  // 2 と数えないことを固定しておく (prompt_chars は本文の代わりに出す唯一の手がかり)。
  it("counts Unicode code points", () => {
    insert({ prompt: "a\u{1F600}" });

    expect(repo.listRecent()[0]?.prompt_chars).toBe(2);
  });

  it("keeps the cost and token columns the listing exists for", () => {
    insert({ ts: 1000, model: "claude-opus-5", cwd: "E:/Document/Ars", total_tokens: 556 });

    const [row] = repo.listRecent();
    expect(row).toMatchObject({
      ts: 1000,
      service: "anatomia",
      provider: "claude",
      model: "claude-opus-5",
      cwd: "E:/Document/Ars",
      input_tokens: 2,
      output_tokens: 554,
      total_tokens: 556,
      cost_usd: 0.1,
      status: "ok",
    });
  });

  it("clears prompt bodies past the cutoff in chunks and keeps their length for the listing", () => {
    const old1 = insert({ ts: 1000, prompt: "old prompt", metadata_json: JSON.stringify({ timeoutMs: 5 }) });
    const old2 = insert({ ts: 1500, prompt: "older", metadata_json: "not json" });
    const fresh = insert({ ts: 5000, prompt: "fresh" });

    expect(repo.clearPromptsOlderThan(2000, 1, 9_999)).toBe(1);
    expect(repo.clearPromptsOlderThan(2000, 10, 9_999)).toBe(1);
    expect(repo.clearPromptsOlderThan(2000, 10, 9_999)).toBe(0);

    const rows = db.prepare("SELECT id, prompt, metadata_json FROM cost_one_shot_calls ORDER BY id").all() as Array<{ id: number; prompt: string; metadata_json: string }>;
    expect(rows.map((r) => r.prompt)).toEqual(["", "", "fresh"]);
    expect(JSON.parse(rows[0]!.metadata_json)).toEqual({ timeoutMs: 5, prompt_chars: 10, prompt_cleared_at: 9_999 });
    expect(JSON.parse(rows[1]!.metadata_json)).toEqual({ prompt_chars: 5, prompt_cleared_at: 9_999 });
    const listed = new Map(repo.listRecent().map((r) => [r.id, r.prompt_chars]));
    expect([listed.get(old1), listed.get(old2), listed.get(fresh)]).toEqual([10, 5, 5]);
  });

  it("purges whole audit rows past the audit cutoff", () => {
    insert({ ts: 1000 });
    insert({ ts: 1500 });
    insert({ ts: 5000 });
    expect(repo.purgeOlderThan(2000, 1)).toBe(1);
    expect(repo.purgeOlderThan(2000, 10)).toBe(1);
    expect(repo.listRecent().map((r) => r.ts)).toEqual([5000]);
  });

  it("returns the newest call first and honours the limit", () => {
    insert({ ts: 1000, prompt: "old" });
    insert({ ts: 3000, prompt: "newest" });
    insert({ ts: 2000, prompt: "middle" });

    expect(repo.listRecent().map((r) => r.ts)).toEqual([3000, 2000, 1000]);
    expect(repo.listRecent(1).map((r) => r.ts)).toEqual([3000]);
  });
});
