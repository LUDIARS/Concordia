/**
 * 拠点間ワンショット調査の実行 (adapter)。 依頼を受けた側で `claude -p` を 1 回だけ、
 * 読み取り専用の道具で動かす。 同時実行は 1 本、 待ち行列は INQUIRY_QUEUE_LIMIT 本まで。
 *
 * @implements spec/feature/federation-link.md §拠点間ワンショット調査 (SPEC-FED-INQUIRY)
 */
import { execFile, type ChildProcess } from "node:child_process";
import { spawnOneShot, resolveModel } from "@ludiars/one-shot";
import { windowsTreeKillArgs } from "../processes/runner.js";
import { recordLocalOneShot } from "../cost/one-shot-recorder.js";
import { claudeLaunch } from "../rules/claude-runner.js";
import { buildInquiryPrompt, inquiryClaudeArgs, truncateInquiryOutput } from "./inquiry-policy.js";
import { redactFederationText } from "./federation-redact.js";
import { inquiryReadSettings } from "./inquiry-read-settings.js";
import type { SiteWorkspaceResolver } from "./site-workspace-env.js";
import type { FederationActor } from "./site-actor.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import {
  createInquiryRateWindow,
  decideInquiryIntake,
  inquiryReceiptLine,
  inquiryRefusalMessage,
  type InquiryRateWindow,
} from "./inquiry-intake.js";

export const INQUIRY_QUEUE_LIMIT = 3;
const STDERR_TAIL = 400;

export interface InquiryRunRequest {
  origin: string;
  prompt: string;
  project?: string;
  timeoutSec: number;
  /** 調査を操作した人 (依頼元の Discord で確かめた人)。 無ければ実行しない。 */
  actor?: FederationActor;
}

export interface InquiryRunResult {
  ok: boolean;
  output: string;
  error: string | null;
  durationMs: number;
}

export type InquiryRunner = (request: InquiryRunRequest) => Promise<InquiryRunResult>;

/** セッション・コーディネータの識別子を子へ渡さない (別セッションを名乗らせない)。 */
export function inquiryEnvironment(source: NodeJS.ProcessEnv): NodeJS.ProcessEnv {
  const env = { ...source };
  for (const key of Object.keys(env)) {
    if (/^(CONCORDIA_|LICTOR_|CLAUDECODE$|CLAUDE_CODE_SESSION|CODEX_THREAD_ID$)/.test(key)) delete env[key];
  }
  return env;
}

async function terminate(child: ChildProcess): Promise<void> {
  if (!child.pid || child.exitCode !== null) return;
  if (process.platform === "win32") {
    await new Promise<void>((done) => {
      execFile("taskkill.exe", windowsTreeKillArgs(child.pid!), { windowsHide: true }, () => done());
    });
    return;
  }
  try { process.kill(-child.pid, "SIGKILL"); } catch { /* already gone */ }
}

async function runClaudeOnce(input: { cwd: string; prompt: string; timeoutMs: number }): Promise<{ ok: boolean; output: string; error: string | null }> {
  // npm 版 (claude.cmd のみ) の拠点でも cmd.exe を挟まずに起動する (2026-10-11 MELPOT)。
  const launch = await claudeLaunch();
  const settings = await inquiryReadSettings(input.cwd);
  return new Promise((done) => {
    let output = "";
    let stderr = "";
    let stopReason: string | null = null;
    let kill: Promise<void> | null = null;
    const child = spawnOneShot(launch.file, [...launch.prefixArgs, ...inquiryClaudeArgs(resolveModel("opus", "claude"), settings)], {
      cwd: input.cwd,
      env: inquiryEnvironment(process.env),
      windowsHide: true,
      shell: false,
      detached: process.platform !== "win32",
      stdio: ["pipe", "pipe", "pipe"],
    });
    const stop = (reason: string): void => {
      if (kill) return;
      stopReason = reason;
      kill = terminate(child);
    };
    const timer = setTimeout(() => stop(`実行期限 (${Math.round(input.timeoutMs / 1000)} 秒) を超えました`), input.timeoutMs);
    child.stdout!.setEncoding("utf8").on("data", (text: string) => {
      output += text;
      if (output.length > 2 * 64_000) stop("出力が大きすぎるため停止しました");
    });
    child.stderr!.setEncoding("utf8").on("data", (text: string) => { stderr = (stderr + text).slice(-STDERR_TAIL); });
    child.stdin!.on("error", (error) => stop(`標準入力に書けませんでした: ${error.message}`));
    child.on("error", (error) => { stopReason = error.message; });
    child.on("close", (code) => {
      clearTimeout(timer);
      void Promise.resolve(kill).then(() => done({
        ok: code === 0 && !stopReason,
        output,
        error: stopReason ?? (code === 0 ? null : (stderr.trim() || `claude exit ${code}`)),
      }));
    });
    child.stdin!.end(input.prompt, "utf8");
  });
}

export function createInquiryRunner(deps: {
  /**
   * 調査する場所を、 依頼が名指しした許可リストのキーから選ぶ (SPEC-FED-SITE-WORKSPACES)。 許可リストに無い・
   * 名指しが無く選べないときは調査しない。 作業ルート全体を既定にしない。
   */
  resolveWorkspace: SiteWorkspaceResolver;
  /** 実行側の持ち主の判定 (env の CONCORDIA_OWNER_*)。 未注入なら誰も持ち主ではない (全部断る)。 */
  inputAuthority?: InputAuthorityResolver;
  /**
   * 別アカウント (組織名義の API キー) で調査を動かせるか。 false の間は個人ログインで動かさないため全部断る。
   * 既定 false (読取ガードの hook と別アカウント起動の --bare が両立するまで、 本番は false のまま)。
   */
  separateAccountReady?: () => boolean;
  /** 依頼元ごとの回数の窓。 既定は 1 時間に 5 回。 */
  rateWindow?: InquiryRateWindow;
  /** 受付の記録 (依頼元・キー・文字数・判定。 本文なし)。 既定は捨てる。 */
  receipt?: (line: string) => void;
  /** テスト差し替え用。 既定は claude -p。 */
  execute?: (input: { cwd: string; prompt: string; timeoutMs: number }) => Promise<{ ok: boolean; output: string; error: string | null }>;
  now?: () => number;
  /** 費用の記録 (Cc の one-shot 台帳)。 テストでは差し替える。 */
  record?: (input: Parameters<typeof recordLocalOneShot>[0]) => void | Promise<void>;
}): InquiryRunner {
  const execute = deps.execute ?? runClaudeOnce;
  const now = deps.now ?? Date.now;
  const record = deps.record ?? recordLocalOneShot;
  const rateWindow = deps.rateWindow ?? createInquiryRateWindow();
  let running = false;
  const queue: Array<() => void> = [];

  const acquire = async (): Promise<boolean> => {
    if (!running) { running = true; return true; }
    if (queue.length >= INQUIRY_QUEUE_LIMIT) return false;
    await new Promise<void>((wake) => queue.push(wake));
    return true;
  };
  const release = (): void => {
    const next = queue.shift();
    if (next) next(); else running = false;
  };

  return async (request) => {
    const started = now();
    // 受付: 操作した人・別アカウント・回数を見て、 記録を残してから進む (本文は記録しない)。
    const decision = decideInquiryIntake({
      actor: request.actor,
      inputAuthority: deps.inputAuthority,
      separateAccountReady: deps.separateAccountReady?.() === true,
      takeRate: () => rateWindow.take(request.origin, started),
    });
    deps.receipt?.(inquiryReceiptLine({ origin: request.origin, project: request.project, promptLength: request.prompt.length, decision }));
    if (!decision.ok) {
      return { ok: false, output: "", error: inquiryRefusalMessage(decision.reason), durationMs: 0 };
    }
    if (!(await acquire())) {
      return { ok: false, output: "", error: "this site is busy with other inquiries; retry later", durationMs: 0 };
    }
    try {
      const workspace = await deps.resolveWorkspace(request.project);
      if (!workspace.ok) {
        return { ok: false, output: "", error: `inquiry refused: ${workspace.error}`.slice(0, 500), durationMs: now() - started };
      }
      const cwd = workspace.cwd;
      const prompt = buildInquiryPrompt({ origin: request.origin, prompt: request.prompt, cwd });
      const result = await execute({ cwd, prompt, timeoutMs: request.timeoutSec * 1000 });
      void record({
        ts: started,
        service: "concordia",
        provider: "claude",
        command: "claude -p",
        model: null,
        cwd,
        prompt,
        status: result.ok ? "ok" : "error",
        exit_code: null,
        duration_ms: now() - started,
        metadata_json: JSON.stringify({ kind: "federation-inquiry", origin: request.origin, error: result.error }),
      });
      return {
        ok: result.ok,
        output: truncateInquiryOutput(result.output, undefined, cwd),
        error: result.error ? redactFederationText(result.error, cwd).slice(0, 500) : null,
        durationMs: now() - started,
      };
    } catch (error) {
      return { ok: false, output: "", error: redactFederationText(String(error)).slice(0, 500), durationMs: now() - started };
    } finally {
      release();
    }
  };
}
