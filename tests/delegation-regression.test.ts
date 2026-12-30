import { describe, expect, it } from "vitest";
import { existsSync, mkdirSync, mkdtempSync, readFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { makeTestApp } from "./helpers/test-app.js";
import { SEED_ARS_ROOT } from "../src/control/seed-cwd-rebase.js";
import type { SpawnRequest } from "../src/control/spawner.js";
import { isKnowledgeArticleCallName } from "../src/delegation/knowledge-article-templates.js";
import { isTendentiaGrokCallName, TENDENTIA_GROK_CALL_NAMES } from "../src/personal-contract/tendentia-grok.js";

const EXPECTED_SEED_CALLS = [
  // 2026-10-14 neco 指示: Opus を先頭、Fable を 5 番目。
  "opus",
  "opus-gemini",
  // GPT-6 Astra (2026-09 追加)
  "astra-mid",
  // Astra With Sidecar (2026-09-29、spec/feature/astra-with-sidecar.md)。 2026-11-21 から call_only (選択肢に出さない)。
  "astra-with-sidecar",
  // Gemini 4 Neon (2026-11-20 neco 指示、 Antigravity CLI で起動)。 2026-11-21 neco 指示「Neon を Astra の下に」。
  "neon",
  "grok",
  // astra-xhigh は 2026-10-03 に廃止 (neco 指示「Astra の xhigh を消して」)。
  "sol",
  "fable",
  // Gemini 4 Argon。 既定は Neon なので Neon より後。
  "argon",
  "sonnet-ask",
  "sonnet-walk",
  // バグバウンティの仕分け (読み取り専用、spec/feature/bug-bounty.md §17.2)。 bounty runtime だけが invoke する。
  "bounty-triage-review",
  "sonnet",
  "luna-xhigh",
  "haiku",
  "luna",
  "forum-claude-session",
  "forum-codex-session",
  "impl-from-design",
  "review-duo",
  "fix-bug",
  "refactor",
  "task-process",
  "morning-tasks",
  // daily-goal-runner は 2026-10-14 に廃止 (デイリーゴールは専用セッションを起動しない、spec/feature/daily-goal-run.md)。
  "gemma4-12-impl",
  "test-qa",
  // レビュー・脆弱性対応・カイゼン + タスク種別別 Caller (sort_order 未指定 → 既定 1000、 call_name ASC 順)
  "ai-note-biweekly-review",
  // メール検知後に Quaestor の mail-actions が invoke する受け皿 2 本。 cron からは呼ばない。
  "ci-failure-fix",
  "claude-knowledge-evaluation",
  "claude-notion-knowledge-article",
  "daily-review-autofix",
  "deps-sweep-daily",
  "deps-sweep-repo",
  "design-analysis-opus",
  "design-hard-fable",
  // ディレクターワークフロー (2026-08-20 neco 指示、spec/feature/director-workflow.md)
  "director-issue-scout",
  "director-task-organize",
  "director-task-pull",
  "genius-ingest-daily",
  // GitHub Issue (Cc ラベル) 検知後に Cc が invoke する受け皿。 cron からは呼ばない。
  "github-issue-fix",
  "grok-knowledge-article",
  "grok-knowledge-research",
  // Tendentia が Grok に頼む 8 つ (2026-12-25 K.M. さん決定、spec/feature/tendentia-grok-delegation.md)
  "grok-trend-audience-daily",
  "grok-trend-calendar",
  "grok-trend-cause-samples",
  "grok-trend-context",
  "grok-trend-daily",
  "grok-trend-miss-review",
  "grok-trend-population",
  "grok-trend-profile-words",
  "kaizen-daily",
  "ludiars-review-daily-dual",
  "ludiars-review-weekly",
  "ludiars-status-daily",
  "quaestor-invoice-monthly",
  "quaestor-mail-sweep",
  "quaestor-mail-watch-renew",
  "steam-persona-daily",
  // チーム朝礼 / 定例 (2026-08-17 neco 指示、 チームごとに fanout する parttimer)
  "team-review-regular",
  "team-standup-daily",
  "vulnerability-response-daily",
  "vultus-catalog-refresh-daily",
  // review-sonnet5 / ludiars-review-daily は置換後に物理削除する。
] as const;

const EXPLICIT_SEED_SORT_ORDERS = [
  5, 6, 12, 13, 14, 15, 20, 25, 29, 45, 46, 47, 50, 60, 70, 75, 80, 90, 100, 105, 110, 120, 130, 140, 150, 160,
];

interface Template {
  id: string;
  call_name: string;
  target_provider: string;
  emoji: string;
  sort_order: number;
  forum_tag: boolean;
  default_cwd: string | null;
  title: string;
  category: string;
  input_schema: Array<{ name: string; type: "string" | "number" | "boolean"; required: boolean }>;
}

describe("delegation seed regression", () => {
  it("keeps the active seed delegation set explicit", async () => {
    const env = await makeTestApp();
    const res = await env.app.request("/v1/delegation/templates");
    expect(res.status).toBe(200);
    const json = (await res.json()) as { templates: Template[] };
    expect(json.templates.map((t) => t.call_name)).toEqual(EXPECTED_SEED_CALLS);
    expect(json.templates.map((t) => t.sort_order)).toEqual(
      EXPECTED_SEED_CALLS.map((_callName, index) => EXPLICIT_SEED_SORT_ORDERS[index] ?? 1000),
    );
    expect(json.templates.find((t) => t.call_name === "sol")?.emoji).toBe("☀️");
    expect(json.templates.find((t) => t.call_name === "luna-xhigh")?.emoji).toBe("🌏");
    expect(json.templates.find((t) => t.call_name === "luna")?.emoji).toBe("🌙");
    expect(json.templates.filter((t) => t.target_provider === "agy").map((t) => t.call_name)).toEqual(["opus-gemini", "neon", "argon"]);
    expect(json.templates.find((t) => t.call_name === "grok")).toMatchObject({ target_provider: "grok", emoji: "⚡" });
    expect(json.templates.filter((t) => t.forum_tag).map((t) => t.call_name)).toEqual([
      "forum-claude-session",
      "forum-codex-session",
    ]);
  });

  it("starts the role-named template when invoked by a former versioned call_name", async () => {
    const spawnCalls: SpawnRequest[] = [];
    const env = await makeTestApp({
      delegationSpawn: (req) => {
        spawnCalls.push(req);
        return { ok: true, pid: 20_000 + spawnCalls.length, command: ["stub-spawn", req.provider] };
      },
      delegationWorkspaceRoots: [WORKSPACE_ROOT],
    });
    const list = await env.app.request("/v1/delegation/templates");
    const { templates } = (await list.json()) as { templates: Template[] };
    for (const [previous, next] of [["opus-5-5", "opus"], ["sol-6-1", "sol"], ["terra-xhigh", "luna-xhigh"]] as const) {
      const template = templates.find((t) => t.call_name === next)!;
      const args = argsFor(template);
      mirrorSeedCwd(expectedSeedCwd(template, args));
      const invoke = await env.app.request("/v1/delegation/invoke", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ call_name: previous, args, triggered_by: "regression-test", spawn: true }),
      });
      expect(invoke.status, previous).toBe(200);
      const json = (await invoke.json()) as { ok: boolean; run: { call_name: string } };
      expect(json.ok, previous).toBe(true);
      expect(json.run.call_name).toBe(next);
      expect(spawnCalls.at(-1)?.env?.CONCORDIA_DELEGATION_CALL_NAME).toBe(next);
    }
  });

  it("invokes every active seed delegation through the public API", async () => {
    const spawnCalls: SpawnRequest[] = [];
    const env = await makeTestApp({
      delegationSpawn: (req) => {
        spawnCalls.push(req);
        return { ok: true, pid: 10_000 + spawnCalls.length, command: ["stub-spawn", req.provider] };
      },
      // seed の default_cwd は本社の Ars ルートで書かれている。 本社以外の PC でも同じ結果に
      // なるよう、その構成を写した workspace root を渡し、seed cwd の読み替えを通す。
      delegationWorkspaceRoots: [WORKSPACE_ROOT],
    });
    const withNoExternalAutoModel = await withFastFamulusFallback(async () => {
      const list = await env.app.request("/v1/delegation/templates");
      const { templates } = (await list.json()) as { templates: Template[] };

      for (const template of templates) {
        const args = argsFor(template);
        mirrorSeedCwd(expectedSeedCwd(template, args));
        const invoke = await env.app.request("/v1/delegation/invoke", {
          method: "POST",
          headers: { "content-type": "application/json" },
          body: JSON.stringify({
            call_name: template.call_name,
            args,
            triggered_by: "regression-test",
            spawn: true,
            options: template.target_provider === "codex-sdk" ? { model_reasoning_effort: "high" } : undefined,
          }),
        });
        if (isTendentiaGrokCallName(template.call_name)) {
          // 画面のセッションを起こさない専用の経路。 保存先の無い呼び方は断る (通す側は tests/tendentia-grok-delegation.test.ts)。
          expect(invoke.status, template.call_name).toBe(400);
          expect(await invoke.json()).toMatchObject({ error: "tendentia_cwd_required" });
          continue;
        }
        expect(invoke.status, template.call_name).toBe(200);
        const json = (await invoke.json()) as {
          ok: boolean;
          run: { id: string; call_name: string; target_provider: string; status: string; args: Record<string, unknown> };
          rendered_prompt: string;
          prompt_file_path: string;
        };
        expect(json.ok, template.call_name).toBe(true);
        expect(json.run.call_name).toBe(template.call_name);
        expect(json.run.target_provider).toBe(template.target_provider);
        expect(json.run.status).toBe("spawned");
        expect(json.run.args).toEqual(args);
        expect(json.rendered_prompt.trim().length).toBeGreaterThan(0);
        expect(existsSync(json.prompt_file_path)).toBe(true);

        const promptFile = readFileSync(json.prompt_file_path, "utf8");
        if (isKnowledgeArticleCallName(template.call_name)) {
          expect(promptFile, template.call_name).toBe(json.rendered_prompt);
        } else if (template.category === "parttimer") {
          // パートタイマーはタスク本文を先頭に置く別書式 (delegation/parttimer-inject.ts)。
          // 見出しは template title、 run のメタ情報は末尾へ回す。
          expect(promptFile.split(/\r?\n/)[0], template.call_name).toBe(`# ${template.title}`);
          expect(promptFile, template.call_name).toContain(`run: ${template.call_name} / run_id: ${json.run.id}`);
          expect(promptFile, template.call_name).toContain("## 終わり方 (成功でも失敗でも必ず最後まで)");
          expect(promptFile, template.call_name).not.toContain("## Concordia コンテキスト");
        } else {
          expect(promptFile).toContain(`# Delegation: ${template.call_name}`);
        }
        // 段階注入は廃止済み (spec/feature/delegation-implementation-inject.md)。
        // どの kind でもタスク本文は初回 prompt file に載る (伏せない)。
        expect(promptFile).toContain(json.rendered_prompt.trim().split(/\r?\n/)[0]);
        expect(promptFile).not.toContain("## 第 1 段階: 調査ブリーフ");

        const req = spawnCalls.at(-1);
        expect(req, template.call_name).toBeDefined();
        expect(req?.mode).toBe("window");
        expect(req?.title).toBe(`delegation:${template.call_name}`);
        expect(req?.env?.CONCORDIA_DELEGATION_RUN_ID).toBe(json.run.id);
        expect(req?.env?.CONCORDIA_DELEGATION_CALL_NAME).toBe(template.call_name);
        expect(req?.env?.CONCORDIA_DELEGATION_PROMPT_FILE).toBe(json.prompt_file_path);
        expect(req?.cwd).toBe(expectedCwd(template, args));
        expect(req?.cwd === undefined || existsSync(req.cwd), template.call_name).toBe(true);
      }
    });

    expect(withNoExternalAutoModel).toBeUndefined();
    expect(spawnCalls).toHaveLength(EXPECTED_SEED_CALLS.length - TENDENTIA_GROK_CALL_NAMES.size);
    // seed テンプレ 1 本ずつを invoke → prompt file 書き出し → DB 記録まで通す直列ループ。
    // テンプレが増えるたびに既定 5s を超えるため、本数に見合う timeout を明示する。
  }, 30000);
});

/** seed の本社 Ars ルートを写した workspace root (この PC に本社のパスが無いときに使われる)。 */
const WORKSPACE_ROOT = mkdtempSync(join(tmpdir(), "concordia-seed-root-"));

function seedRelative(cwd: string): string | null {
  const normalized = cwd.replace(/\//g, "\\");
  if (normalized.toLowerCase() === SEED_ARS_ROOT.toLowerCase()) return "";
  return normalized.toLowerCase().startsWith(`${SEED_ARS_ROOT.toLowerCase()}\\`)
    ? normalized.slice(SEED_ARS_ROOT.length + 1)
    : null;
}

function mirrorSeedCwd(cwd: string | undefined): void {
  const relative = cwd ? seedRelative(cwd) : null;
  if (relative !== null) mkdirSync(join(WORKSPACE_ROOT, ...relative.split("\\")), { recursive: true });
}

function argsFor(template: Template): Record<string, unknown> {
  const args: Record<string, unknown> = {};
  for (const item of template.input_schema) {
    args[item.name] = valueFor(item.name, item.type);
  }
  return args;
}

function valueFor(name: string, type: "string" | "number" | "boolean"): unknown {
  if (type === "number") return 7;
  if (type === "boolean") return true;
  switch (name) {
    case "context_extra": return "Regression context";
    case "date": return "2026-07-04";
    case "description": return "Regression bug description";
    case "design_path": return "spec/design.md";
    case "goal": return "reduce coupling";
    case "reproduce_steps": return "run the regression command";
    case "target": return "src/example.ts";
    // seed と同じ本社のパス。 この PC に無ければ WORKSPACE_ROOT 側へ読み替えられる。
    case "target_repo": return `${SEED_ARS_ROOT}\\Concordia`;
    case "task": return "Implement the regression exercise";
    case "task_list": return "- #1 [Concordia] regression delegation task";
    default: return `regression-${name}`;
  }
}

function expectedSeedCwd(template: Template, args: Record<string, unknown>): string | undefined {
  if (!template.default_cwd) return undefined;
  return template.default_cwd.replace(
    /\$\{target_repo(?::[^}]*)?\}/g,
    String(args.target_repo ?? ""),
  );
}

/** 本社のパスが実在すればそのまま、無ければ WORKSPACE_ROOT へ読み替えた先で起動する。 */
function expectedCwd(template: Template, args: Record<string, unknown>): string | undefined {
  const seedCwd = expectedSeedCwd(template, args);
  const relative = seedCwd ? seedRelative(seedCwd) : null;
  if (!seedCwd || relative === null || existsSync(seedCwd)) return seedCwd;
  // 読み替えは workspace root の書き方 (この OS の区切り) で継ぐ。
  return relative ? join(WORKSPACE_ROOT, ...relative.replace(/\\+$/, "").split("\\")) : WORKSPACE_ROOT;
}

async function withFastFamulusFallback<T>(fn: () => Promise<T>): Promise<T> {
  const prevComSpec = process.env.ComSpec;
  const prevPath = process.env.PATH;
  process.env.ComSpec = "Z:\\concordia-test\\missing-cmd.exe";
  process.env.PATH = "";
  try {
    return await fn();
  } finally {
    if (prevComSpec === undefined) delete process.env.ComSpec;
    else process.env.ComSpec = prevComSpec;
    if (prevPath === undefined) delete process.env.PATH;
    else process.env.PATH = prevPath;
  }
}
