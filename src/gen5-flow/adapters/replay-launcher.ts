/**
 * 再試遊の argv をシェル無しで起動する (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-07)。
 *
 * cwd は設定のもの、 stdin は閉じ、 stdout / stderr は読み捨てる (結果は Ingenium が変更列へ返す)。
 * 時間切れ・停止のときはプロセスの木ごと止める (Windows は taskkill /T)。 exit / error を必ず受けて片付ける。
 */
import { spawn } from "node:child_process";
import type { Gen5ReplayConfig } from "../domain/project-config.js";
import type { Gen5ReplayLauncher, Gen5ReplayOutcome } from "../application/driver-ports.js";

const MINUTE_MS = 60_000;

function killTree(pid: number | undefined): void {
  if (!pid) return;
  if (process.platform === "win32") {
    const killer = spawn("taskkill", ["/PID", String(pid), "/T", "/F"], { stdio: "ignore", windowsHide: true });
    killer.on("error", () => { /* taskkill が無い環境: 子は exit を待つ側で片付く */ });
    return;
  }
  try { process.kill(-pid, "SIGKILL"); } catch { try { process.kill(pid, "SIGKILL"); } catch { /* 既に終わっている */ } }
}

export class ProcessGen5ReplayLauncher implements Gen5ReplayLauncher {
  constructor(private readonly env: () => NodeJS.ProcessEnv = () => process.env) {}

  run(config: Gen5ReplayConfig, signal: AbortSignal): Promise<Gen5ReplayOutcome> {
    return new Promise((resolve) => {
      if (signal.aborted) {
        resolve({ exitCode: null, timedOut: false, error: "停止中のため起動しませんでした" });
        return;
      }
      let settled = false;
      let timedOut = false;
      const child = spawn(config.command, config.args, {
        cwd: config.cwd, shell: false, windowsHide: true, stdio: ["ignore", "ignore", "ignore"],
        detached: process.platform !== "win32", env: this.env(),
      });
      const finish = (outcome: Gen5ReplayOutcome) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        signal.removeEventListener("abort", onAbort);
        resolve(outcome);
      };
      const timer = setTimeout(() => { timedOut = true; killTree(child.pid); }, config.timeout_minutes * MINUTE_MS);
      timer.unref?.();
      const onAbort = () => killTree(child.pid);
      signal.addEventListener("abort", onAbort, { once: true });
      child.once("error", (error) => {
        finish({ exitCode: null, timedOut: false, error: (error as NodeJS.ErrnoException).code ?? "spawn_failed" });
      });
      child.once("exit", (code) => finish({ exitCode: code, timedOut, error: null }));
    });
  }
}
