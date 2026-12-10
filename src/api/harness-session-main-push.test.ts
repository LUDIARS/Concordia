/**
 * SPEC-HARNESS-MAIN-PUSH の実経路: /v1/harness/gate は起動される git push だけを main 直 push とし、
 * `git -C` の checkout のブランチは Cc 自身が読む (hook の申告を使わない)。
 */
import { afterAll, beforeAll, beforeEach, describe, expect, it } from "vitest";
import { Hono } from "hono";
import { execFileSync } from "node:child_process";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { HarnessAuditRepo } from "../db/harness-audit-repo.js";
import { HarnessRulesRepo } from "../db/harness-rules-repo.js";
import { createHarnessBlackbox } from "../harness/blackbox-engine.js";
import { seedHarnessRules } from "../subsidiary/harness-seed.js";
import { harnessSessionRouter } from "./harness-session.js";

let dir = "";

/** 指定ブランチを checkout した空の repo。セッション hook の git 設定は持ち込まない。 */
function repository(name: string, branch: string): string {
  const path = join(dir, name).replace(/\\/g, "/");
  const env = Object.fromEntries(Object.entries(process.env).filter(([key]) => !key.startsWith("GIT_")));
  execFileSync("git", ["init", "--quiet", `--initial-branch=${branch}`, path], { env, windowsHide: true });
  return path;
}

async function makeApp() {
  const db = makeTestDb();
  const rules = new HarnessRulesRepo(testDbPort(db));
  await seedHarnessRules(rules);
  const app = new Hono();
  app.route("/v1/harness", harnessSessionRouter({ audit: new HarnessAuditRepo(testDbPort(db)), rules, blackbox: createHarnessBlackbox(db) }));
  return app;
}

async function rulesFor(command: string, branch: string, extra: Record<string, unknown> = {}): Promise<string[]> {
  const res = await (await makeApp()).request("/v1/harness/gate", { method: "POST", headers: { "content-type": "application/json" },
    body: JSON.stringify({ action: { tool: "Bash", command, cwd: dir, branch, ...extra }, session_id: "sess-push" }) });
  const body = await res.json() as { hits: Array<{ rule: string; decision: string }> };
  return body.hits.filter((hit) => hit.rule === "no-main-push").map((hit) => hit.decision);
}

describe("/v1/harness/gate main push (SPEC-HARNESS-MAIN-PUSH)", () => {
  let onMain = "";
  let onTopic = "";

  beforeAll(() => {
    dir = mkdtempSync(join(tmpdir(), "cc-main-push-"));
    onMain = repository("on-main", "main");
    onTopic = repository("on-topic", "feat/x");
  });
  afterAll(() => { rmSync(dir, { recursive: true, force: true }); });
  beforeEach(() => {
    process.env.CONCORDIA_PROMPT_ANALYZER = "off";
    process.env.CONCORDIA_PROMPT_RESEARCH = "0";
  });

  it("main の cwd でも、本文に git push を含むだけのコマンドは止めない", async () => {
    const heredoc = ["node - <<'EOF'", "console.log('git push origin main')", "EOF"].join("\n");
    expect(await rulesFor(heredoc, "main")).toEqual([]);
    expect(await rulesFor("git worktree add -b fix/push-gate ../.wt-push main", "main")).toEqual([]);
  });

  it("main の cwd の ref 省略 push は止める", async () => {
    expect(await rulesFor("git push", "main")).toContain("deny");
  });

  it("git -C の checkout のブランチで判定する", async () => {
    expect(await rulesFor(`git -C ${onMain} push`, "feat/x")).toContain("deny");
    expect(await rulesFor(`git -C ${onTopic} push`, "main")).toEqual([]);
  });

  it("hook が申告した checkout のブランチは使わない", async () => {
    expect(await rulesFor(`git -C ${onMain} push`, "feat/x", { pushDirectoryBranches: { [onMain]: "feat/x" } }))
      .toContain("deny");
  });
});
