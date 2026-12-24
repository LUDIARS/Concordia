/**
 * Tendentia の Grok 委託を起こし、終わるまで見る。
 *
 * - 起こした側だけがプロセスを止める。run が閉じられたこと (Tendentia が受け取った・あきらめた) は DB を見て知り、
 *   自分が持つ子プロセスを止める。番号だけを頼りに止めないので、番号が使い回されても別のプロセスを止めない。
 * - 結果は一時ファイルへ書いてから名前を付ける。途中の内容を Tendentia に見せない。
 * - 自動のやり直しや、別の鍵への切り替えはしない。断られたら `failed` で閉じる。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import { spawn as nodeSpawn, type ChildProcess } from "node:child_process";
import { link, mkdir, rm, writeFile } from "node:fs/promises";
import type { DelegationRepo, DelegationRunRow } from "../../db/delegation-repo.js";
import { stopSessionByLictorPid } from "../../control/stop-session.js";
import { createChildLogger } from "../../shared/logger.js";
import { emitDelegationRunChanged } from "../run-events.js";
import { grokHeadlessArgs, grokHeadlessEnv, grokHeadlessHome, resolveGrokBinary } from "./command.js";
import { checkResultPath } from "./request.js";
import { readGrokResult } from "./result.js";
import { removeStartedMarker, writeStartedMarker } from "./started-marker.js";

const log = createChildLogger("delegation/tendentia-grok");

/** Tendentia が待つ 15 分より長くし、閉じ忘れたときだけ働かせる。 */
export const GROK_RUN_LIMIT_MS = 20 * 60_000;
const POLL_MS = 3_000;
/** run の行は起動の後に作られるので、それを待つ上限。 */
const ROW_WAIT_MS = 60_000;
const OUTPUT_LIMIT = 4_000_000;
const RUNNING: ReadonlySet<string> = new Set(["spawned", "running"]);

export interface GrokRunnerDeps {
  repo: Pick<DelegationRepo, "findRun" | "updateRunStatus">;
  spawn?: (file: string, args: readonly string[], options: { env: NodeJS.ProcessEnv; cwd: string }) => ChildProcess;
  resolveBinary?: () => string | null;
  home?: string;
  env?: NodeJS.ProcessEnv;
  stop?: (child: ChildProcess) => Promise<unknown>;
  emitChanged?: (run: DelegationRunRow) => void;
  now?: () => number;
  limitMs?: number;
  pollMs?: number;
}

export interface GrokRunRequest {
  runId: string;
  callName: string;
  prompt: string;
  promptPath: string;
  model: string;
  cwd: string;
  savePath: string;
}

export type GrokStart = { ok: true; pid: number | null; command: string[]; done: Promise<void> } | { ok: false; error: string };

/** 起こした子。Concordia が終わるときに一緒に止める (結果を受け取る相手がいなくなるため)。 */
const live = new Set<ChildProcess>();
let exitHookInstalled = false;

function alive(child: ChildProcess): boolean {
  return child.pid !== undefined && child.exitCode === null && child.signalCode === null;
}

function track(child: ChildProcess): void {
  if (!exitHookInstalled) {
    exitHookInstalled = true;
    process.once("exit", () => { for (const running of live) if (alive(running)) running.kill(); });
  }
  live.add(child);
  child.once("close", () => live.delete(child));
}

/** 終了をまだ受け取っていない子だけを止める (その間、番号は使い回されない)。 */
async function stopOwnChild(child: ChildProcess): Promise<unknown> {
  if (!alive(child)) return null;
  return process.platform === "win32" ? stopSessionByLictorPid(child.pid!) : child.kill("SIGKILL");
}

export async function startTendentiaGrok(request: GrokRunRequest, deps: GrokRunnerDeps): Promise<GrokStart> {
  const binary = (deps.resolveBinary ?? resolveGrokBinary)();
  if (!binary) return { ok: false, error: "grok_cli_not_found" };
  const parentEnv = deps.env ?? process.env;
  const home = deps.home ?? grokHeadlessHome(parentEnv);
  const args = grokHeadlessArgs({ prompt: request.prompt, model: request.model, home });
  const spawn = deps.spawn ?? ((file, argv, options) =>
    nodeSpawn(file, [...argv], { ...options, shell: false, windowsHide: true, stdio: ["ignore", "pipe", "pipe"] }));
  let child: ChildProcess;
  try {
    await mkdir(home, { recursive: true });
    await writeStartedMarker(request.promptPath, (deps.now ?? Date.now)());
    child = spawn(binary, args, { env: grokHeadlessEnv(parentEnv), cwd: home });
    // 起動直後の失敗 (実行できないファイルなど) を、起動の結果として返す。
    const output = collectOutput(child);
    await new Promise<void>((resolve, reject) => {
      child.once("spawn", resolve);
      child.once("error", reject);
    });
    track(child);
    const done = supervise(child, output, request, deps).catch((error: unknown) => {
      log.error({ run_id: request.runId, err: (error as Error).message }, "tendentia grok supervision failed");
    });
    // 記録に残す命令には、本文の代わりに依頼文のファイルを書く。
    const command = [binary, ...args.map((arg, index) => (index === 1 ? `@${request.promptPath}` : arg))];
    log.info({ run_id: request.runId, call_name: request.callName, spawn_pid: child.pid ?? null }, "tendentia grok started");
    return { ok: true, pid: child.pid ?? null, command, done };
  } catch (error) {
    await removeStartedMarker(request.promptPath).catch(() => undefined);
    return { ok: false, error: `grok_spawn_failed: ${(error as NodeJS.ErrnoException).code ?? (error as Error).message}` };
  }
}

interface CollectedOutput { text: () => string; tooLarge: () => boolean; closed: Promise<number | null>; onTooLarge: (stop: () => void) => void }

function collectOutput(child: ChildProcess): CollectedOutput {
  const chunks: Buffer[] = [];
  let size = 0;
  let stop: (() => void) | null = null;
  child.stdout?.on("data", (chunk: Buffer) => {
    size += chunk.length;
    if (size > OUTPUT_LIMIT) stop?.();
    else chunks.push(chunk);
  });
  // stderr は読み捨てる (詰まると子が止まる)。内容は記録に残さない。
  child.stderr?.resume();
  const closed = new Promise<number | null>((resolve) => child.once("close", (code) => resolve(code)));
  return { text: () => Buffer.concat(chunks).toString("utf8"), tooLarge: () => size > OUTPUT_LIMIT, closed, onTooLarge: (fn) => { stop = fn; } };
}

async function supervise(child: ChildProcess, output: CollectedOutput, request: GrokRunRequest, deps: GrokRunnerDeps): Promise<void> {
  const stop = deps.stop ?? stopOwnChild;
  let limitHit = false;
  let closedByCaller = false;
  let checking = false;
  output.onTooLarge(() => void stop(child));
  const limit = setTimeout(() => { limitHit = true; void stop(child); }, deps.limitMs ?? GROK_RUN_LIMIT_MS);
  const poll = setInterval(() => {
    if (checking) return;
    checking = true;
    deps.repo.findRun(request.runId)
      .then((run) => {
        if (run && !RUNNING.has(run.status) && run.status !== "launching" && run.status !== "queued") {
          closedByCaller = true;
          void stop(child);
        }
      })
      .catch(() => undefined) // 一時的に読めないときは次の回で見る
      .finally(() => { checking = false; });
  }, deps.pollMs ?? POLL_MS);
  const code = await output.closed;
  clearTimeout(limit);
  clearInterval(poll);
  if (closedByCaller) return;
  const run = await waitForRunningRow(request.runId, deps);
  if (!run) return;
  const error = limitHit ? "grok_time_limit" : output.tooLarge() ? "grok_output_too_large" : code !== 0 ? `grok_exit_${code ?? "signal"}`
    : await saveResult(output.text(), request);
  const updated = await deps.repo.updateRunStatus(request.runId, error ? "failed" : "completed", error);
  if (updated) (deps.emitChanged ?? emitDelegationRunChanged)(updated);
  log.info({ run_id: request.runId, call_name: request.callName, error }, "tendentia grok finished");
}

/** 起動の記録が済んで、まだ誰にも閉じられていない run。閉じられていたら null。 */
async function waitForRunningRow(runId: string, deps: GrokRunnerDeps): Promise<DelegationRunRow | null> {
  const until = Date.now() + ROW_WAIT_MS;
  for (;;) {
    const run = await deps.repo.findRun(runId);
    if (run && RUNNING.has(run.status)) return run;
    if (run && run.status !== "launching" && run.status !== "queued") return null;
    if (Date.now() >= until) return null;
    await new Promise((resolve) => setTimeout(resolve, Math.min(deps.pollMs ?? POLL_MS, 500)));
  }
}

/** 返事を保存する。だめなら理由を返す。 */
async function saveResult(stdout: string, request: GrokRunRequest): Promise<string | null> {
  const result = readGrokResult(stdout);
  if (!result.ok) return result.error;
  const target = await checkResultPath(request.cwd, request.savePath);
  if (!target.ok) return target.error;
  const temporary = `${target.path}.${request.runId}.tmp`;
  try {
    await writeFile(temporary, result.json, { encoding: "utf8", flag: "wx" });
    // link は同じ名前があれば失敗するので、既にあるファイルを上書きしない。
    await link(temporary, target.path);
    return null;
  } catch {
    return "tendentia_result_write_failed";
  } finally {
    await rm(temporary, { force: true }).catch(() => undefined);
  }
}
