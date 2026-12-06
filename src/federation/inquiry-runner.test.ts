import { mkdtemp } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { describe, expect, it, vi } from "vitest";
import { INQUIRY_QUEUE_LIMIT, createInquiryRunner, inquiryEnvironment } from "./inquiry-runner.js";
import type { SiteWorkspaceResolver } from "./site-workspace-env.js";
import { createInquiryRateWindow } from "./inquiry-intake.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";

const OWNER = "333333333333333333";
const ownerOnly: InputAuthorityResolver = (platform, userId) => (platform === "discord" && userId === OWNER ? "owner" : "other");
/** 受付を通す条件 (持ち主の操作・別アカウントで動かせる・回数に余裕)。 */
const OPEN = { inputAuthority: ownerOnly, separateAccountReady: () => true, rateWindow: createInquiryRateWindow({ max: 100, windowMs: 1000 }) };
const WHO = { actor: { platform: "discord" as const, user_id: OWNER } };

const allowAt = (cwd: string): SiteWorkspaceResolver => async (key) => ({ ok: true, key: key ?? "only", cwd });

describe("inquiryEnvironment", () => {
  it("drops session and coordinator identity", () => {
    const env = inquiryEnvironment({ PATH: "p", CONCORDIA_SESSION_ID: "s", LICTOR_SESSION: "l", CLAUDECODE: "1" });
    expect(env).toEqual({ PATH: "p" });
  });
});

describe("createInquiryRunner", () => {
  it("runs once in the allowlisted directory with the read-only preface and records cost", async () => {
    const root = await mkdtemp(join(tmpdir(), "cc-inquiry-"));
    const seen: Array<{ cwd: string; prompt: string; timeoutMs: number }> = [];
    const recorded: unknown[] = [];
    const run = createInquiryRunner({ ...OPEN,
      resolveWorkspace: allowAt(root),
      execute: async (input) => { seen.push(input); return { ok: true, output: "answer", error: null }; },
      record: (input) => { recorded.push(input); },
    });
    const result = await run({ ...WHO, origin: "hq", prompt: "見て", timeoutSec: 60 });
    expect(result).toMatchObject({ ok: true, output: "answer", error: null });
    expect(seen[0]).toMatchObject({ cwd: root, timeoutMs: 60_000 });
    expect(seen[0]!.prompt).toContain("変更しないでください");
    expect(recorded).toHaveLength(1);
  });

  it("refuses a project outside the site's allowlist without running (C4)", async () => {
    const resolveWorkspace = vi.fn<SiteWorkspaceResolver>(async () => ({ ok: false, error: "not in the allowlist" }));
    const run = createInquiryRunner({ ...OPEN, resolveWorkspace, execute: async () => { throw new Error("must not run"); }, record: () => {} });
    const result = await run({ ...WHO, origin: "hq", prompt: "x", project: "NoSuchProject123", timeoutSec: 60 });
    expect(resolveWorkspace).toHaveBeenCalledWith("NoSuchProject123");
    expect(result.ok).toBe(false);
    expect(result.error).toContain("not in the allowlist");
  });

  it("redacts secrets and caps the returned output", async () => {
    const run = createInquiryRunner({ ...OPEN,
      resolveWorkspace: allowAt(tmpdir()),
      execute: async () => ({ ok: true, output: `token=abc123secret ${"x".repeat(40_000)}`, error: null }),
      record: () => {},
    });
    const result = await run({ ...WHO, origin: "hq", prompt: "x", timeoutSec: 60 });
    expect(result.output).not.toContain("abc123secret");
    expect(result.output.length).toBeLessThanOrEqual(16_000);
  });

  it("runs one at a time and rejects beyond the queue limit", async () => {
    let active = 0;
    let peak = 0;
    const releases: Array<() => void> = [];
    const run = createInquiryRunner({ ...OPEN,
      resolveWorkspace: allowAt(tmpdir()),
      record: () => {},
      execute: () => new Promise((done) => {
        active += 1;
        peak = Math.max(peak, active);
        releases.push(() => { active -= 1; done({ ok: true, output: "", error: null }); });
      }),
    });
    const running = Array.from({ length: INQUIRY_QUEUE_LIMIT + 1 }, () => run({ ...WHO, origin: "hq", prompt: "x", timeoutSec: 60 }));
    const rejected = await run({ ...WHO, origin: "hq", prompt: "x", timeoutSec: 60 });
    expect(rejected.ok).toBe(false);
    expect(rejected.error).toContain("busy");
    let settled = 0;
    const all = Promise.all(running.map((pending) => pending.finally(() => { settled += 1; })));
    while (settled < running.length) {
      await new Promise((tick) => setTimeout(tick, 0));
      releases.shift()?.();
    }
    expect((await all).every((result) => result.ok)).toBe(true);
    expect(peak).toBe(1);
  });
});

describe("inquiry intake (重大 1)", () => {
  const mustNotRun = async (): Promise<never> => { throw new Error("must not run"); };

  it("refuses requests without a human operator (AI session / API) and from non-owners, recording only metadata", async () => {
    const receipts: string[] = [];
    const run = createInquiryRunner({ ...OPEN, resolveWorkspace: allowAt(tmpdir()), execute: mustNotRun, record: () => {}, receipt: (line) => receipts.push(line) });
    const anonymous = await run({ origin: "site-b", prompt: "秘密の依頼本文", project: "repo", timeoutSec: 60 });
    expect(anonymous.ok).toBe(false);
    expect(anonymous.error).toContain("no human operator");
    const other = await run({ origin: "site-b", prompt: "x", timeoutSec: 60, actor: { platform: "discord", user_id: "444444444444444444" } });
    expect(other.error).toContain("only the owner");
    expect(receipts[0]).toBe("federation inquiry receipt origin=site-b key=repo prompt_chars=7 decision=refused:actor_missing");
    expect(receipts.join("\n")).not.toContain("秘密の依頼本文");
  });

  it("does not run on the personal login until the separate account is available", async () => {
    const run = createInquiryRunner({ ...OPEN, separateAccountReady: () => false, resolveWorkspace: allowAt(tmpdir()), execute: mustNotRun, record: () => {} });
    const result = await run({ ...WHO, origin: "hq", prompt: "x", timeoutSec: 60 });
    expect(result.ok).toBe(false);
    expect(result.error).toContain("separate (organization) account");
    const unset = createInquiryRunner({ ...OPEN, separateAccountReady: undefined, resolveWorkspace: allowAt(tmpdir()), execute: mustNotRun, record: () => {} });
    expect((await unset({ ...WHO, origin: "hq", prompt: "x", timeoutSec: 60 })).ok).toBe(false);
  });

  it("limits inquiries per origin", async () => {
    const run = createInquiryRunner({
      ...OPEN, rateWindow: createInquiryRateWindow({ max: 1, windowMs: 60_000 }), resolveWorkspace: allowAt(tmpdir()),
      execute: async () => ({ ok: true, output: "", error: null }), record: () => {},
    });
    expect((await run({ ...WHO, origin: "site-b", prompt: "x", timeoutSec: 60 })).ok).toBe(true);
    expect((await run({ ...WHO, origin: "site-b", prompt: "x", timeoutSec: 60 })).error).toContain("too many");
    expect((await run({ ...WHO, origin: "site-c", prompt: "x", timeoutSec: 60 })).ok).toBe(true);
  });

  it("replaces the workspace path with <workspace> and redacts the error text", async () => {
    const root = await mkdtemp(join(tmpdir(), "cc-inquiry-mask-"));
    const run = createInquiryRunner({
      ...OPEN, resolveWorkspace: allowAt(root),
      execute: async () => ({ ok: false, output: `${root}/src/a.ts を見た`, error: `failed in ${root} token=abcdef123456` }), record: () => {},
    });
    const result = await run({ ...WHO, origin: "hq", prompt: "x", timeoutSec: 60 });
    expect(result.output).toContain("<workspace>");
    expect(result.output).not.toContain(root);
    expect(result.error).not.toContain(root);
    expect(result.error).not.toContain("abcdef123456");
  });
});
