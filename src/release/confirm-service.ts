/**
 * 確認フローの状態機械。
 *
 *   pending --start--> confirming --ok--> confirmed
 *                          |  \--ng--> pending (main に戻す)
 *                          \--(起動失敗)--> failed (自動で main に戻す)
 *
 * Excubitor の答えが分からないとき (時間切れ・切断) は、 送り直さずに今の状態を読んで決める。
 * それでも分からなければ、 行を今の段 (pending / confirming) に残し、 同じコマンドで続けられるようにする。
 *
 * 起動は必ず Excubitor 経由。 main 版と develop 版は同一ポートなので **同時に起動しない** —
 * 必ず「片方を stop してから もう片方を start」する。
 *
 * spec/feature/develop-confirm-flow.md §6-7。
 */

import type { ConfirmRunRow, ConfirmRunsRepo } from "../db/confirm-runs-repo.js";
import type { ExcubitorClient } from "../excubitor/client.js";
import { BUILD_CONTROL_TIMEOUT_MS, developServiceCode } from "../excubitor/client.js";
import type { MemoriaClient } from "../memoria/client.js";
import type { TaskStore } from "../taskflow/store.js";
import { buildClone } from "./build.js";
import { resolveClonePaths } from "./clone-paths.js";
import { promoteDevelopToMain, syncDevelopClone, syncMainClone } from "./git-ops.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("release/confirm");

/** develop 起動後、 liveness が立つのを待つ (プローブ間隔ぶん遅れて反映されるため)。 */
const LIVENESS_TRIES = 10;
const LIVENESS_INTERVAL_MS = 3_000;
/** 状態を読み直すだけの要求の期限。 */
const STATE_TIMEOUT_MS = 10_000;

/** 起動・停止の結果。 unknown は「答えが分からず、 今の状態からも決められない」。 */
type Step = { ok: true } | { ok: false; unknown: boolean; error: string };

export interface ConfirmServiceDeps {
  taskStore?: TaskStore;
  repo: ConfirmRunsRepo;
  excubitor: ExcubitorClient;
  memoria?: MemoriaClient;
  resolveWorkspaceRoots: () => string[];
  /** テスト用の待機差し替え。 */
  sleep?: (ms: number) => Promise<void>;
}

export interface ConfirmActionResult {
  ok: boolean;
  /** 人間に返す 1 行サマリ (Discord にそのまま出す)。 */
  message: string;
  runs: ConfirmRunRow[];
}

export class ConfirmService {
  /** 操作の途中のサービス。 ビルドを待つ間に、 同じサービスの切り替えを重ねない。 */
  private readonly busy = new Set<string>();

  constructor(private readonly deps: ConfirmServiceDeps) {}

  private sleep(ms: number): Promise<void> {
    return (this.deps.sleep ?? ((d: number) => new Promise((r) => setTimeout(r, d))))(ms);
  }

  /**
   * 確認開始: develop クローンを同期 → ビルド → main 版を止めて develop 版を起動。
   * 起動できなければ自動で main 版に戻す (= 「機能追加によるダウン」への唯一の自動対応)。
   */
  start(serviceCode: string, approvedBy: string): Promise<ConfirmActionResult> {
    return this.exclusive(serviceCode, () => this.startConfirm(serviceCode, approvedBy));
  }

  private async startConfirm(serviceCode: string, approvedBy: string): Promise<ConfirmActionResult> {
    const runs = await this.deps.repo.listOpenForService(serviceCode);
    if (runs.length === 0) {
      return { ok: false, message: `確認待ちの変更がありません (${serviceCode})`, runs: [] };
    }

    const repoName = runs[0].repo_name;
    const paths = await resolveClonePaths(repoName, this.deps.resolveWorkspaceRoots());
    if (!paths.develop) {
      return {
        ok: false,
        message: `develop クローンが見つかりません (${repoName})。 tools/ensure-develop-clones.mjs --apply で用意してください`,
        runs,
      };
    }

    const synced = await syncDevelopClone(paths.develop);
    if (!synced.ok) return this.fail(runs, `develop 同期に失敗: ${synced.error}`);
    const developSha = synced.stdout;
    for (const run of runs) {
      await this.deps.repo.setDevelopSha(run.id, developSha);
      await this.deps.repo.setStartApproval(run.id, approvedBy);
    }

    const built = await buildClone(paths.develop);
    if (!built.ok) return this.keep(runs, "pending", `ビルドに失敗: ${built.error}`);

    // 排他切替: main を止めてから develop を起動する。
    const stopped = await this.stop(serviceCode);
    if (!stopped.ok) {
      // 止まったと確かめられないまま、 同じポートの develop 版は起動しない。
      const restored = await this.startUp(serviceCode);
      return this.keep(runs, "pending", `main 版を止められませんでした (${
        restored.ok ? "main 版は動いています" : "main 版が動いているか分かりません。 Excubitor で確かめてください"}): ${stopped.error}`);
    }
    const started = await this.startUp(developServiceCode(serviceCode));
    if (!started.ok) {
      const message = `develop 版の起動に失敗しました (${restoredText(await this.rollbackToMain(serviceCode))}): ${started.error}`;
      // 答えが切れただけなら develop が悪いとは言えない。 待ちのまま残し、 もう一度始められるようにする。
      return started.unknown ? this.keep(runs, "pending", message) : this.fail(runs, message);
    }

    const alive = await this.waitForLiveness(developServiceCode(serviceCode));
    if (alive === false) {
      return this.fail(runs, `develop 版が起動しませんでした (${restoredText(await this.rollbackToMain(serviceCode))})`);
    }

    for (const run of runs) await this.deps.repo.setStatus(run.id, "confirming", null);
    log.info({ service: serviceCode, runs: runs.length, develop_sha: developSha }, "confirm started");
    return {
      ok: true,
      message:
        `${serviceCode} を develop 版で起動しました (${runs.length} 件の変更 / ${developSha.slice(0, 7)})` +
        `${built.ran ? "" : " ※ビルド不要のリポのためビルドはスキップ"}\n` +
        `確認できたら \`/confirm ok ${serviceCode}\`、 やめるなら \`/confirm ng ${serviceCode}\``,
      runs: await this.deps.repo.listOpenForService(serviceCode),
    };
  }

  /** 確認 OK: develop を main に ff 反映 → main 版で起動し直す → 確認タスクを done に。 */
  ok(serviceCode: string, approvedBy: string): Promise<ConfirmActionResult> {
    return this.exclusive(serviceCode, () => this.promote(serviceCode, approvedBy));
  }

  private async promote(serviceCode: string, approvedBy: string): Promise<ConfirmActionResult> {
    const runs = (await this.deps.repo.listOpenForService(serviceCode)).filter((r) => r.status === "confirming");
    if (runs.length === 0) {
      return { ok: false, message: `確認中の変更がありません (${serviceCode})。 先に /confirm start してください`, runs: [] };
    }
    const firstApprovers = new Set(runs.map((run) => run.start_approved_by).filter(Boolean));
    if (firstApprovers.size !== 1 || firstApprovers.has(approvedBy)) {
      return {
        ok: false,
        message: "main 反映には、確認開始者とは別 principal の承認が必要です",
        runs,
      };
    }
    const approvedShas = new Set(runs.map((run) => run.develop_sha).filter(Boolean));
    if (approvedShas.size !== 1) {
      return this.fail(runs, "確認対象の exact develop SHA を一意に確定できません");
    }
    const approvedSha = [...approvedShas][0]!;

    const paths = await resolveClonePaths(runs[0].repo_name, this.deps.resolveWorkspaceRoots());
    const gitCwd = paths.develop ?? paths.main;
    if (!gitCwd) return this.fail(runs, `クローンが見つかりません (${runs[0].repo_name})`);

    const promoted = await promoteDevelopToMain(gitCwd, approvedSha);
    if (!promoted.ok) return this.fail(runs, `main 反映に失敗: ${promoted.error}`);

    // main 版で起動し直す (develop 版は止める)。 main クローンの同期に失敗しても
    // 起動自体は行い、 その旨を人間に伝える (黙って古い main を動かさない)。
    let warn = "";
    if (paths.main) {
      const mainSync = await syncMainClone(paths.main);
      if (!mainSync.ok) warn = `\n⚠️ main クローンの同期は見送りました: ${mainSync.error}`;
    }
    const stopped = await this.stop(developServiceCode(serviceCode));
    if (!stopped.ok) {
      return this.keep(runs, "confirming", `main 反映は済みましたが develop 版を止められませんでした (main 版は起動していません): ${stopped.error}`);
    }
    const started = await this.startUp(serviceCode);
    if (!started.ok) {
      const message = `main 反映は済みましたが main 版の起動に失敗しました: ${started.error}`;
      return started.unknown ? this.keep(runs, "confirming", message) : this.fail(runs, message);
    }

    // 反映も起動も済んでいる。 確認の行を全部閉じてからタスクを閉じる (1 件の失敗で、 残りを確認中のままにしない)。
    for (const run of runs) {
      await this.deps.repo.setPromotionApproval(run.id, approvedBy);
      await this.deps.repo.setStatus(run.id, "confirmed", null);
    }
    const openTasks: string[] = [];
    for (const run of runs) {
      await this.completeMemoriaTask(run).catch((e: unknown) => {
        log.warn({ run: run.id, err: (e as Error).message }, "確認タスクを完了にできなかった");
        openTasks.push(`#${run.pr_number}`);
      });
    }
    if (openTasks.length > 0) warn += `\n⚠️ 確認タスクを完了にできませんでした: ${openTasks.join("、")}`;
    log.info({ service: serviceCode, runs: runs.length, main_sha: promoted.stdout }, "confirm ok → main");
    return {
      ok: true,
      message: `${serviceCode}: develop を main に反映し、 main 版で起動しました (${runs.length} 件の確認を完了)${warn}`,
      runs: [],
    };
  }

  /** 確認中止: main 版に戻し、 確認は pending へ戻す (やり直せる)。 */
  ng(serviceCode: string, reason?: string): Promise<ConfirmActionResult> {
    return this.exclusive(serviceCode, () => this.abandon(serviceCode, reason));
  }

  private async abandon(serviceCode: string, reason?: string): Promise<ConfirmActionResult> {
    const runs = (await this.deps.repo.listOpenForService(serviceCode)).filter((r) => r.status === "confirming");
    if (runs.length === 0) {
      return { ok: false, message: `確認中の変更がありません (${serviceCode})`, runs: [] };
    }
    if (!await this.rollbackToMain(serviceCode)) {
      // 確認中のままにする。 もう一度 ng を出せば、 続きから戻せる。
      return this.keep(runs, "confirming",
        `${serviceCode}: main 版に戻せませんでした。 もう一度 \`/confirm ng ${serviceCode}\` を試すか、 Excubitor で起動してください`);
    }
    for (const run of runs) await this.deps.repo.setStatus(run.id, "pending", reason ?? "確認中止");
    return {
      ok: true,
      message: `${serviceCode}: main 版に戻しました。 確認は待ち状態に戻しています${reason ? ` (理由: ${reason})` : ""}`,
      runs: await this.deps.repo.listOpenForService(serviceCode),
    };
  }

  list(): Promise<ConfirmRunRow[]> {
    return this.deps.repo.listOpen();
  }

  private async exclusive(serviceCode: string, action: () => Promise<ConfirmActionResult>): Promise<ConfirmActionResult> {
    if (this.busy.has(serviceCode)) {
      return { ok: false, message: `${serviceCode} は別の確認操作の途中です。 終わってからもう一度試してください`, runs: [] };
    }
    this.busy.add(serviceCode);
    try {
      return await action();
    } finally {
      this.busy.delete(serviceCode);
    }
  }

  /** Excubitor が今どう見ているか。 true=動いている / false=止まっている / null=分からない。 */
  private async running(code: string): Promise<boolean | null> {
    const service = await this.deps.excubitor.findService(code, STATE_TIMEOUT_MS).catch(() => null);
    if (service?.state === "running" || service?.state === "healthy") return true;
    if (service?.state === "stopped" || service?.state === "crashed") return false;
    return null;
  }

  private async stop(code: string): Promise<Step> {
    let error: string;
    try {
      const result = await this.deps.excubitor.control(code, "stop");
      if (result.ok) return { ok: true };
      error = result.stderr?.slice(0, 300) || "停止エラー";
    } catch (e) {
      log.warn({ service: code, err: (e as Error).message }, "停止の結果が分からない");
      error = "Excubitor の応答が分かりません";
    }
    // 止まっているサービスの停止も失敗で返る。 止まっていれば、 目的は果たしている。
    return await this.running(code) === false ? { ok: true } : { ok: false, unknown: true, error };
  }

  private async startUp(code: string): Promise<Step> {
    try {
      const result = await this.deps.excubitor.control(code, "start", BUILD_CONTROL_TIMEOUT_MS);
      return result.ok ? { ok: true } : { ok: false, unknown: false, error: result.stderr?.slice(0, 300) || "起動エラー" };
    } catch (e) {
      log.warn({ service: code, err: (e as Error).message }, "起動の結果が分からない");
    }
    // 頼みは届いているかもしれない。 送り直さずに、 今の状態を読む。
    return await this.running(code) === true ? { ok: true } : { ok: false, unknown: true, error: "Excubitor の応答が分かりません" };
  }

  /** develop 版を止めて main 版を起動する (切り戻し)。 main 版が起動したら true。 */
  private async rollbackToMain(serviceCode: string): Promise<boolean> {
    // develop 版を止められなくても main 版の起動は試す (ポートが空いていなければ Excubitor が断る)。
    const stopped = await this.stop(developServiceCode(serviceCode));
    if (!stopped.ok) log.warn({ service: serviceCode, error: stopped.error }, "develop 版を止められない");
    const started = await this.startUp(serviceCode);
    if (!started.ok) log.warn({ service: serviceCode, error: started.error }, "main 版への切り戻しに失敗した (手動で起動が要る)");
    return started.ok;
  }

  /** liveness が立つまで待つ。 true=生存 / false=死亡確定 / null=判定不能 (プローブ履歴が無い)。 */
  private async waitForLiveness(code: string): Promise<boolean | null> {
    let last: boolean | null = null;
    for (let i = 0; i < LIVENESS_TRIES; i += 1) {
      await this.sleep(LIVENESS_INTERVAL_MS);
      last = await this.deps.excubitor.isAlive(code).catch(() => null);
      if (last === true) return true;
    }
    // 履歴が一度も付かない (= プローブ対象外のサービス) 場合は死亡と断定しない。
    return last;
  }

  private async completeMemoriaTask(run: ConfirmRunRow): Promise<void> {
    if (this.deps.taskStore) {
      if (!run.actio_task_ref || !this.deps.taskStore.updateStatus) throw new Error("Actio confirmation task migration required");
      await this.deps.taskStore.updateStatus(run.repo_name, run.actio_task_ref, "done", null);
      return;
    }
    if (!run.memoria_task_id || !this.deps.memoria) return;
    try {
      await this.deps.memoria.completeTask(run.memoria_task_id);
    } catch (e) {
      // Memoria が落ちていても確認自体は成立している。 記録だけ残して続行する。
      log.warn({ task_id: run.memoria_task_id, err: (e as Error).message }, "確認タスクの done 化に失敗");
    }
  }

  private async fail(runs: ConfirmRunRow[], message: string): Promise<ConfirmActionResult> {
    for (const run of runs) await this.deps.repo.setStatus(run.id, "failed", message);
    log.warn({ runs: runs.length, message }, "confirm failed");
    return { ok: false, message: `⚠️ ${message}`, runs };
  }

  /** 今の段に留め、 原因を残したまま同じコマンドで再試行できるようにする。 */
  private async keep(runs: ConfirmRunRow[], status: "pending" | "confirming", message: string): Promise<ConfirmActionResult> {
    for (const run of runs) await this.deps.repo.setStatus(run.id, status, message);
    log.warn({ runs: runs.length, status, message }, "confirm attempt failed; retry remains possible");
    return { ok: false, message: `⚠️ ${message}`, runs };
  }
}

function restoredText(restored: boolean): string {
  return restored ? "main 版に戻しました" : "main 版にも戻せませんでした。 Excubitor で起動してください";
}
