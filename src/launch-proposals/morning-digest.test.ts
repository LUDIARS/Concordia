import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { isQuietHours } from "../shared/quiet-hours.js";
import {
  DEFAULT_MORNING_DIGEST_HOUR,
  MORNING_DIGEST_LAST_SENT_DATE_KEY,
  decideMorningDigest,
  formatLocalDateKey,
  normalizeMorningDigestHour,
  renderMorningDigest,
} from "./morning-digest-policy.js";
import { createMorningDigestRunner, type MorningDigestRunnerPorts } from "./morning-digest-runner.js";
import { LaunchProposalsRepository } from "./repository.js";
import { LaunchProposalsService } from "./service.js";
import type { LaunchProposal } from "./proposal-domain.js";

function localTimeMs(year: number, month: number, day: number, hour: number, minute = 0): number {
  return new Date(year, month - 1, day, hour, minute, 0, 0).getTime();
}

function sampleProposal(patch: Partial<LaunchProposal> = {}): LaunchProposal {
  const now = localTimeMs(2026, 12, 20, 7, 30);
  return {
    id: "lp_1",
    kind: "kaizen-fix",
    source_key: "kaizen-1",
    project: "Concordia",
    title: "設定値の整理",
    body: "詳細本文",
    task_reference: null,
    preferred_target: null,
    origin_ref: null,
    issuer: "kaizen",
    state: "pending",
    selected_stages: null,
    selected_commander: null,
    selected_target: null,
    run_note: null,
    ticket_id: null,
    launched_session_id: null,
    launch_error: null,
    dismiss_reason: null,
    target_site_id: null,
    site_proposal_id: null,
    hq_proposal_id: null,
    created_at: now,
    updated_at: now,
    expires_at: now + 7 * 86_400_000,
    ...patch,
  };
}

/** tsconfig の lib (ES2023) に無い Promise.withResolvers の代わり。 */
function deferred(): { promise: Promise<void>; resolve: () => void } {
  let resolve!: () => void;
  const promise = new Promise<void>((r) => {
    resolve = r;
  });
  return { promise, resolve };
}

describe("朝のまとめポリシー (morning-digest-policy)", () => {
  it("normalizes digest hour with 0..23 bounds and default 8", () => {
    expect(DEFAULT_MORNING_DIGEST_HOUR).toBe(8);
    expect(normalizeMorningDigestHour(undefined)).toBe(8);
    expect(normalizeMorningDigestHour("10")).toBe(10);
    expect(normalizeMorningDigestHour(0)).toBe(0);
    expect(normalizeMorningDigestHour(23)).toBe(23);
    expect(normalizeMorningDigestHour(-1)).toBe(8);
    expect(normalizeMorningDigestHour(24)).toBe(8);
    expect(normalizeMorningDigestHour("invalid")).toBe(8);
    expect(normalizeMorningDigestHour("10.5")).toBe(8);
    expect(normalizeMorningDigestHour("10am")).toBe(8);
  });

  it("decides send/skip according to quiet hours, digest hour, pending count and lastSentDate", () => {
    const t0759 = localTimeMs(2026, 12, 20, 7, 59);
    const t0800 = localTimeMs(2026, 12, 20, 8, 0);
    const t0200 = localTimeMs(2026, 12, 20, 2, 0);
    const t2300 = localTimeMs(2026, 12, 20, 23, 0);
    const today = formatLocalDateKey(t0800);
    const yesterday = formatLocalDateKey(localTimeMs(2026, 12, 19, 8, 0));

    expect(decideMorningDigest({ nowMs: t0759, digestHour: 8, pendingCount: 2, lastSentDate: null, quiet: false }))
      .toEqual({ kind: "skip", reason: "before_hour" });
    expect(decideMorningDigest({ nowMs: t0800, digestHour: 8, pendingCount: 0, lastSentDate: null, quiet: false }))
      .toEqual({ kind: "skip", reason: "no_proposals" });
    expect(decideMorningDigest({ nowMs: t0800, digestHour: 8, pendingCount: 2, lastSentDate: null, quiet: false }))
      .toEqual({ kind: "send", dateKey: today });
    expect(decideMorningDigest({ nowMs: t0800, digestHour: 8, pendingCount: 2, lastSentDate: today, quiet: false }))
      .toEqual({ kind: "skip", reason: "already_sent_today" });
    expect(decideMorningDigest({ nowMs: t0800, digestHour: 8, pendingCount: 2, lastSentDate: yesterday, quiet: false }))
      .toEqual({ kind: "send", dateKey: today });
    expect(decideMorningDigest({ nowMs: t0200, digestHour: 2, pendingCount: 2, lastSentDate: null, quiet: true }))
      .toEqual({ kind: "skip", reason: "quiet_hours" });
    expect(decideMorningDigest({ nowMs: t2300, digestHour: 8, pendingCount: 2, lastSentDate: null, quiet: true }))
      .toEqual({ kind: "skip", reason: "quiet_hours" });
  });

  it("renders counts and summaries, neutralizes mentions, and preserves the control link within the transport limit", () => {
    const fakeSecret = ["token", "=", "fake", "val", "987654321"].join("");
    const text = renderMorningDigest({
      dateKey: "2026-12-20",
      controlUrl: "https://cc.example.test/control",
      proposals: [
        sampleProposal({ id: "lp_o1", kind: "owner-task", project: "Cc", title: "@everyone 本人のタスク", issuer: null }),
        sampleProposal({ id: "lp_k1", kind: "kaizen-fix", project: "Concordia", title: `<@123456> 修正案 ${fakeSecret}`, issuer: "kaizen" }),
        sampleProposal({ id: "lp_a1", kind: "agent-request", project: "Nexus", title: "@here 出し手依頼", issuer: "dots" }),
      ],
    });
    expect(text).toContain("朝の確認 (2026-12-20)");
    expect(text).toContain("本人のタスク: 1 件");
    expect(text).toContain("カイゼン: 1 件");
    expect(text).toContain("出し手の依頼: 1 件");
    expect(text).toContain("https://cc.example.test/control");
    expect(text).not.toMatch(/@everyone|@here|<@123456>/i);
    expect(text).not.toContain("fakeval987654321");

    const many = Array.from({ length: 40 }, (_, i) =>
      sampleProposal({ id: `lp_${i}`, kind: i % 3 === 0 ? "owner-task" : i % 3 === 1 ? "kaizen-fix" : "agent-request", title: `${"😀".repeat(120)}-${i}` }),
    );
    const capped = renderMorningDigest({
      dateKey: "2026-12-20",
      controlUrl: "https://cc.example.test/control",
      proposals: many,
    });
    expect(capped.length).toBeLessThanOrEqual(1900);
    expect(capped.endsWith("<https://cc.example.test/control>")).toBe(true);

    const invalidUrl = "https://cc.example.test/control?token=fixture";
    const fallback = renderMorningDigest({ dateKey: "2026-12-20", controlUrl: invalidUrl, proposals: [] });
    expect(fallback).toContain("Web の /control から確認・実行・見送りできます。");
    expect(fallback).not.toContain(invalidUrl);
  });
});

describe("朝のまとめランナー (morning-digest-runner)", () => {
  function setupRunner(initialNowMs: number, initialHour = 8) {
    const db = makeTestDb();
    const repo = new LaunchProposalsRepository(testDbPort(db));
    let nowMs = initialNowMs;
    let digestHour = initialHour;
    const kv = new Map<string, string>();
    const posted: string[] = [];
    let postShouldSucceed = true;
    let saveShouldSucceed = true;
    const log = { info: vi.fn(), warn: vi.fn() };

    const service = new LaunchProposalsService({
      store: repo,
      launchPort: {
        async issueAndConsumeTicket(input) {
          return { ticketId: `ot_${input.proposalId}`, created: true };
        },
        async launchCommanderWithTicket() {
          return { ok: true, launchedSessionId: "sess-1", spawnId: "sp-1", launchOrigin: "self", replayed: false };
        },
      },
      now: () => nowMs,
    });

    const buildRunner = (overrides: Partial<MorningDigestRunnerPorts> = {}) =>
      createMorningDigestRunner({
        expirePending: (ts) => service.expirePending(ts),
        readPending: (ts, limit) => repo.readMorningDigest(ts, limit),
        digestHour: () => digestHour,
        state: {
          get: (key) => kv.get(key) ?? null,
          set: async (key, value) => {
            if (!saveShouldSucceed) throw new Error("store unavailable");
            kv.set(key, value);
          },
        },
        postToControlChannel: async (text) => {
          if (!postShouldSucceed) return false;
          posted.push(text);
          return true;
        },
        controlUrl: () => "https://cc.example.test/control",
        now: () => nowMs,
        isQuietHours: (ms) => isQuietHours(new Date(ms)),
        log,
        ...overrides,
      });

    return {
      service,
      kv,
      posted,
      log,
      buildRunner,
      setNow: (ms: number) => { nowMs = ms; },
      setHour: (hour: number) => { digestHour = hour; },
      setPostShouldSucceed: (ok: boolean) => { postShouldSucceed = ok; },
      setSaveShouldSucceed: (ok: boolean) => { saveShouldSucceed = ok; },
    };
  }

  it("受け入れ条件 1: 設定時刻に pending を 1 通へまとめて出し、期限切れを除外し、再起動をまたいでも同日 2 回出さない", async () => {
    const day1At0700 = localTimeMs(2026, 12, 20, 7, 0);
    const h = setupRunner(day1At0700, 8);

    // 期限切れになる提案 + 有効な提案 3 種を作成
    await h.service.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "expired-1",
      project: "Concordia",
      title: "期限切れ提案",
      body: "古い提案",
      nowMs: day1At0700 - 10_000,
      expiresAt: day1At0700 + 30 * 60_000, // 07:30 で期限切れ
    });
    await h.service.createOrFind({
      kind: "owner-task",
      sourceKey: "owner-1",
      project: "Concordia",
      title: "朝のオーナー作業",
      body: "本文",
      nowMs: day1At0700,
    });
    await h.service.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "kaizen-1",
      project: "Concordia",
      title: "カイゼン修正案",
      body: "本文",
      issuer: "kaizen",
      nowMs: day1At0700,
    });
    await h.service.createOrFind({
      kind: "agent-request",
      sourceKey: "agent-1",
      project: "Nexus",
      title: "dots からの依頼",
      body: "本文",
      issuer: "dots",
      nowMs: day1At0700,
    });

    const runner1 = h.buildRunner();

    // 07:59 (設定 8 時より前) → 送らない
    h.setNow(localTimeMs(2026, 12, 20, 7, 59));
    expect(await runner1.tick()).toEqual({ kind: "skip", reason: "before_hour" });
    expect(h.posted).toHaveLength(0);

    // 08:00 → 期限切れ 1 件を除外し、残り 3 件を 1 通へまとめて投稿
    h.setNow(localTimeMs(2026, 12, 20, 8, 0));
    expect(await runner1.tick()).toEqual({ kind: "sent", dateKey: "2026-12-20", count: 3 });
    expect(h.posted).toHaveLength(1);
    expect(h.posted[0]).toContain("確認待ちの提案 3 件");
    expect(h.posted[0]).toContain("朝のオーナー作業");
    expect(h.posted[0]).toContain("カイゼン修正案");
    expect(h.posted[0]).toContain("dots からの依頼");
    expect(h.posted[0]).not.toContain("期限切れ提案");
    expect(h.kv.get(MORNING_DIGEST_LAST_SENT_DATE_KEY)).toBe("2026-12-20");

    // 同じ日の 08:05 に再起動 (= 新しいランナー生成) しても 2 回目は出ない
    const runnerAfterRestart = h.buildRunner();
    h.setNow(localTimeMs(2026, 12, 20, 8, 5));
    expect(await runnerAfterRestart.tick()).toEqual({ kind: "skip", reason: "already_sent_today" });
    h.setNow(localTimeMs(2026, 12, 20, 12, 0));
    expect(await runnerAfterRestart.tick()).toEqual({ kind: "skip", reason: "already_sent_today" });
    expect(h.posted).toHaveLength(1);

    // 翌日の 08:00 には再び 1 通だけ出る
    h.setNow(localTimeMs(2026, 12, 21, 8, 0));
    expect(await runnerAfterRestart.tick()).toEqual({ kind: "sent", dateKey: "2026-12-21", count: 3 });
    expect(h.posted).toHaveLength(2);
  });

  it("0 件のとき・深夜帯のとき・設定時刻変更のときを正しく扱い、投稿失敗時は送信済み記録を残さない", async () => {
    const h = setupRunner(localTimeMs(2026, 12, 20, 8, 0), 8);
    const runner = h.buildRunner();

    // 0 件なら出さない (送信済みも記録しない)
    expect(await runner.tick()).toEqual({ kind: "skip", reason: "no_proposals" });
    expect(h.posted).toHaveLength(0);
    expect(h.kv.get(MORNING_DIGEST_LAST_SENT_DATE_KEY)).toBeUndefined();

    // 提案を 1 件追加し、配信時刻を 10 時に変更
    await h.service.createOrFind({
      kind: "agent-request",
      sourceKey: "req-1",
      project: "Cc",
      title: "設定時刻変更テスト",
      body: "本文",
      issuer: "muse",
      nowMs: localTimeMs(2026, 12, 20, 8, 0),
    });
    h.setHour(10);
    h.setNow(localTimeMs(2026, 12, 20, 9, 59));
    expect(await runner.tick()).toEqual({ kind: "skip", reason: "before_hour" });

    // 深夜帯 (02:00 / 23:00) は設定時刻を満たしていても出さない
    h.setHour(2);
    h.setNow(localTimeMs(2026, 12, 20, 2, 0));
    expect(await runner.tick()).toEqual({ kind: "skip", reason: "quiet_hours" });
    h.setNow(localTimeMs(2026, 12, 20, 23, 0));
    expect(await runner.tick()).toEqual({ kind: "skip", reason: "quiet_hours" });

    // 10:00 に投稿失敗した場合は送信済みキーを保存せず、次の tick で再送できる
    h.setHour(10);
    h.setNow(localTimeMs(2026, 12, 20, 10, 0));
    h.setPostShouldSucceed(false);
    expect(await runner.tick()).toEqual({ kind: "failed", dateKey: "2026-12-20", reason: "post_failed" });
    expect(h.kv.get(MORNING_DIGEST_LAST_SENT_DATE_KEY)).toBeUndefined();

    h.setPostShouldSucceed(true);
    expect(await runner.tick()).toEqual({ kind: "sent", dateKey: "2026-12-20", count: 1 });
    expect(h.posted).toHaveLength(1);
    expect(h.kv.get(MORNING_DIGEST_LAST_SENT_DATE_KEY)).toBe("2026-12-20");
  });

  it("retries saving a confirmed post without posting again", async () => {
    const h = setupRunner(localTimeMs(2026, 12, 20, 8));
    await h.service.createOrFind({
      kind: "owner-task", sourceKey: "save-retry", project: "Cc", title: "保存の再試行", body: "本文",
    });
    const runner = h.buildRunner();
    h.setSaveShouldSucceed(false);
    const failure = { kind: "failed", dateKey: "2026-12-20", reason: "store_error" };
    expect(await runner.tick()).toEqual(failure);
    expect(await runner.tick()).toEqual(failure);
    expect(h.posted).toHaveLength(1);

    h.setSaveShouldSucceed(true);
    expect(await runner.tick()).toEqual({ kind: "skip", reason: "already_sent_today" });
    expect(h.kv.get(MORNING_DIGEST_LAST_SENT_DATE_KEY)).toBe("2026-12-20");
    expect(h.posted).toHaveLength(1);
  });

  it("counts the whole pending queue while showing a bounded sample per kind", async () => {
    const h = setupRunner(localTimeMs(2026, 12, 20, 8));
    for (let i = 0; i < 6; i++) {
      await h.service.createOrFind({
        kind: "owner-task", sourceKey: `count-${i}`, project: "Cc", title: `提案 ${i}`, body: "本文",
      });
    }
    expect(await h.buildRunner().tick()).toMatchObject({ kind: "sent", count: 6 });
    expect(h.posted[0]).toContain("本人のタスク: 6 件");
    expect(h.posted[0]).toContain("ほか 1 件");
  });

  it("blocks a new post during shutdown while a proposal read is in progress", async () => {
    const h = setupRunner(localTimeMs(2026, 12, 20, 8));
    const readStarted = deferred();
    const releaseRead = deferred();
    const runner = h.buildRunner({
      readPending: async () => {
        readStarted.resolve();
        await releaseRead.promise;
        return { proposals: [sampleProposal()], counts: { "kaizen-fix": 1 } };
      },
    });
    const tick = runner.tick();
    await readStarted.promise;
    const stopping = runner.stop();
    releaseRead.resolve();
    expect(await tick).toEqual({ kind: "skip", reason: "stopped" });
    await stopping;
    expect(h.posted).toHaveLength(0);
  });
});
