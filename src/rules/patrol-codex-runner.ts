/**
 * Bounded, tool-free Codex invocation for patrol text; owns its temporary output.
 *
 * 組織キー (OpenAI) で呼ぶので、 起動の前に組織キー予算の「Cc 自身」の枠に予約する。 Codex は 1 回の実行の最大の費用を
 * 出せない (codexOneShotEstimate) ので予約は通らず、 起動しない (閉じたまま。 spec/feature/separate-account-one-shot.md §10.2)。
 */
import { resolveModel } from "@ludiars/one-shot";
import { mkdir, mkdtemp, readFile, rm, stat } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { resolveCodexModelCommand } from "../model-catalog/codex-command.js";
import { recordLocalOneShot } from "../cost/one-shot-recorder.js";
import { redactSecrets, separateAccountCodexLaunch, usableSeparateAccountKey } from "./separate-account-auth.js";
import { separateAccountOpenAiKey } from "./separate-account-key.js";
import { execFileSeparateAccountOneShot } from "./separate-account-spawn.js";
import { orgKeyOneShotBudget } from "./org-key-one-shot-budget-slot.js";
import { selfCaller } from "../org-budget/one-shot-caller.js";
import { codexOneShotEstimate } from "../org-budget/one-shot-plan.js";
import { oneShotRefusalMessage, type OneShotTicket } from "../org-budget/org-key-one-shot-budget.js";

export function patrolCodexArgs(model: string, output: string): string[] {
  return ["exec", "--model", model, "-c", 'model_reasoning_effort="high"',
    "--ephemeral", "--skip-git-repo-check", "--sandbox", "read-only",
    "--disable", "shell_tool", "--disable", "plugins",
    "-c", "mcp_servers={}", "-c", "project_root_markers=[]", "-c", "project_doc_max_bytes=0",
    "-c", 'web_search="disabled"', "--output-last-message", output, "-"];
}

export interface CodexTextResult {
  ok: boolean;
  stdout: string;
  stderr: string;
  /** 別アカウントのキーが無く起動しなかった (stderr に利用者向けの理由が入る。 キーの値は含まない)。 */
  separateAccountUnconfigured?: boolean;
  /** 組織キー予算で止めて起動しなかった (stderr は `org_key_budget_refused:` で始まる)。 */
  orgKeyBudgetRefused?: boolean;
}

export async function runPatrolCodex(prompt: string, timeoutMs: number): Promise<CodexTextResult> {
  return runTextCodex(prompt, { timeoutMs, model: resolveModel("luna", "codex"), purpose: "patrol" });
}

/** @implements spec/feature/shared-available-one-shot.md CC-OS-03 CC-OS-04 */
export async function runTextCodex(prompt: string, options: { timeoutMs: number; model: string; signal?: AbortSignal; purpose: string }): Promise<CodexTextResult> {
  const startedAt = Date.now();
  const { model, timeoutMs, signal } = options;
  if (signal?.aborted) return { ok: false, stdout: "", stderr: "one_shot_cancelled" };
  const cwd = await mkdtemp(join(tmpdir(), "cc-patrol-"));
  let ok = false;
  let stopReason: string | undefined;
  let secrets: string[] = [];
  let ticket: OneShotTicket | null = null;
  try {
    const launch = await resolveCodexModelCommand({
      platform: process.platform, path: process.env.PATH ?? "", nodeExecutable: process.execPath,
      explicit: process.env.CONCORDIA_CODEX_MODEL_CATALOG_EXECUTABLE,
    });
    const output = join(cwd, "answer.txt");
    const inherited = { ...process.env };
    for (const key of Object.keys(inherited)) {
      if (/^(CONCORDIA_|LICTOR_|CLAUDECODE$|CLAUDE_CODE_SESSION|CODEX_THREAD_ID$)/.test(key)) delete inherited[key];
    }
    // 別アカウント (組織名義の API キー) に固定する。 起動ごとに空の CODEX_HOME を作り、 個人の auth.json を読ませない。
    // キーが無ければ起動しない (fail-closed。 spec/feature/separate-account-one-shot.md)。
    const codexHome = join(cwd, "codex-home");
    const apiKey = usableSeparateAccountKey(separateAccountOpenAiKey());
    const account = separateAccountCodexLaunch({ apiKey, args: patrolCodexArgs(model, output), env: inherited, codexHome });
    if (!account.ok) {
      stopReason = account.reason;
      return { ok: false, stdout: "", stderr: account.message, separateAccountUnconfigured: true };
    }
    secrets = apiKey ? [apiKey] : [];
    // 組織キー予算: 呼ぶ前に最大の費用を「Cc 自身」の枠に予約する。 通らなければ起動しない。
    const budget = orgKeyOneShotBudget();
    const begun = budget
      ? await budget.begin({ caller: selfCaller(options.purpose), vendor: "openai", model, estimate: codexOneShotEstimate({ model }), timeoutMs })
      : { ok: false as const, message: oneShotRefusalMessage("budget_unavailable") };
    if (!begun.ok) {
      stopReason = "org_key_budget_refused";
      return { ok: false, stdout: "", stderr: begun.message, orgKeyBudgetRefused: true };
    }
    ticket = begun.ticket;
    await mkdir(codexHome);
    const result = await new Promise<{ ok: boolean; stderr: string }>((resolve) => {
      const child = execFileSeparateAccountOneShot(launch.executable, [...launch.prefixArgs, ...account.args], {
        cwd, env: account.env, shell: false, windowsHide: true, timeout: timeoutMs, killSignal: "SIGKILL",
        maxBuffer: 256 * 1024, encoding: "utf8", signal,
      }, (error, _stdout, stderr) => resolve({
        ok: !error,
        // 認証エラーの文言は API キーの一部を含むので伏せる。
        stderr: error ? redactSecrets(String(stderr || error.message), secrets).slice(-4000) : "",
      }));
      child.stdin?.on("error", () => { child.kill("SIGKILL"); });
      child.stdin?.end(prompt, "utf8");
    });
    if (!result.ok) return { ...result, stdout: "" };
    if ((await stat(output)).size > 16000) throw new Error("patrol_output_limit");
    const stdout = redactSecrets(await readFile(output, "utf8"), secrets);
    ok = stdout.trim().length > 0;
    return { ok, stdout, stderr: ok ? "" : "patrol_empty_output" };
  } catch (error) {
    return { ok: false, stdout: "", stderr: redactSecrets((error as Error).message, secrets) };
  } finally {
    // Codex の出力から usage を読まないので、 見積もり額のまま `estimated` で確定する。
    await ticket?.settle({ model, usage: null });
    void recordLocalOneShot({ ts: startedAt, service: "concordia", provider: "codex", command: "codex exec",
      model, cwd, prompt: redactSecrets(prompt, secrets), status: ok ? "ok" : "error", duration_ms: Date.now() - startedAt,
      metadata_json: JSON.stringify({ purpose: options.purpose, effort: "high", ...(stopReason ? { error: stopReason } : {}) }) });
    await rm(cwd, { recursive: true, force: true });
  }
}
