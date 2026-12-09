import { mkdir, mkdtemp, readdir, rm, utimes, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it } from "vitest";

import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { RetentionPolicyError } from "./policy.js";
import { createRetentionRuntime } from "./retention-runtime.js";

// 実データには触れない。DB はメモリ、退避先は毎回作る一時ディレクトリ。
let root: string;
beforeEach(async () => { root = await mkdtemp(join(tmpdir(), "cc-retention-runtime-")); });
afterEach(async () => { await rm(root, { recursive: true, force: true }); });

const silentLog = { info: () => {}, warn: () => {} };

describe("createRetentionRuntime", () => {
  it("fails at composition time when a period env is invalid", () => {
    expect(() => createRetentionRuntime({
      db: testDbPort(makeTestDb()), env: { CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS: "abc" },
      logArchiveDir: null, channelArchiveDir: null, delegationPromptsDir: null, logRowRetentionDays: 7, log: silentLog,
    })).toThrow(RetentionPolicyError);
  });

  it("removes expired archives, prompt bodies and human bodies end to end", async () => {
    const db = makeTestDb();
    const now = new Date(2026, 11, 6, 2, 0, 0).getTime();
    const logArchiveDir = join(root, "log-archive");
    const channelArchiveDir = join(root, "channel-archives");
    const delegationPromptsDir = join(root, "delegation-prompts");
    await Promise.all([mkdir(logArchiveDir), mkdir(channelArchiveDir), mkdir(delegationPromptsDir)]);
    // ログ行は 7 日で zip へ退避されるので、 zip は 30 - 7 = 23 日で消す (中身の最古が 30 日を超えない)。
    await writeFile(join(logArchiveDir, "transcript_logs-20261110-010000-000.zip"), "old");
    await writeFile(join(logArchiveDir, "transcript_logs-20261205-010000-000.zip"), "new");
    const oldPrompt = join(delegationPromptsDir, "run-old.md");
    await writeFile(oldPrompt, "依頼文");
    await utimes(oldPrompt, new Date(now - 40 * 24 * 60 * 60 * 1000), new Date(now - 40 * 24 * 60 * 60 * 1000));
    await writeFile(join(channelArchiveDir, "old-1-2026-10-01.md"), "old");
    db.prepare(`INSERT INTO cost_one_shot_calls (ts, service, provider, prompt) VALUES (?, 'concordia', 'claude', 'old prompt')`)
      .run(now - 40 * 24 * 60 * 60 * 1000);
    db.prepare(`INSERT INTO chat_messages (channel, author_label, ts, text, metadata) VALUES ('ops', 'a', ?, 'old body', ?)`)
      .run(Math.floor(now / 1000) - 40 * 24 * 60 * 60, JSON.stringify({ discord_user_id: "1" }));

    const runtime = createRetentionRuntime({
      db: testDbPort(db), env: {}, logArchiveDir, channelArchiveDir, delegationPromptsDir, logRowRetentionDays: 7, log: silentLog, nowMs: () => now,
    });
    const result = await runtime.run();

    expect(result.errors).toEqual([]);
    expect(await readdir(logArchiveDir)).toEqual(["transcript_logs-20261205-010000-000.zip"]);
    expect(await readdir(channelArchiveDir)).toEqual([]);
    expect(await readdir(delegationPromptsDir)).toEqual([]);
    expect((db.prepare(`SELECT prompt FROM cost_one_shot_calls`).get() as { prompt: string }).prompt).toBe("");
    expect((db.prepare(`SELECT text FROM chat_messages`).get() as { text: string }).text).toBe("");
  });

  it("runs once per night, records the success and catches up after 24 hours", async () => {
    const db = makeTestDb();
    let now = Date.UTC(2026, 11, 5, 17, 0, 0);
    const runtime = createRetentionRuntime({
      db: testDbPort(db), env: {}, logArchiveDir: null, channelArchiveDir: null, delegationPromptsDir: null, logRowRetentionDays: 7,
      log: silentLog, nowMs: () => now,
    });
    expect(await runtime.tick({ inNightWindow: true })).not.toBeNull();
    expect(db.prepare("SELECT value FROM schema_meta WHERE key = 'retention.last_success_at'").get()).toEqual({ value: String(now) });
    now += 60 * 60 * 1000;
    expect(await runtime.tick({ inNightWindow: true })).toBeNull();
    now += 12 * 60 * 60 * 1000;
    expect(await runtime.tick({ inNightWindow: false })).toBeNull();
    now += 12 * 60 * 60 * 1000;
    expect(await runtime.tick({ inNightWindow: false })).not.toBeNull();
  });
});
