import { randomUUID } from "node:crypto";
import { mkdir, writeFile } from "node:fs/promises";
import { join } from "node:path";
import type { DbQueryable } from "../db/port/types.js";
import { spawnSession } from "../control/spawner.js";
import { personalContractLaunchRefusal } from "../personal-contract/launch-origin.js";
import { recordPendingDelegationSpawn, forgetPendingDelegationSpawnBySpawnId } from "../control/pending-delegation-spawns.js";
import { createChildLogger } from "../shared/logger.js";
import { ChoresRepository } from "./repository.js";
import { ChoresService } from "./service.js";
import { executeChoreCli } from "./cli.js";

export async function createChoresRuntime(db: DbQueryable, workspaceRoot: () => string, isBlocked: () => boolean): Promise<{ service: ChoresService; stop: () => Promise<void> }> {
  const log = createChildLogger("chores");
  const service = new ChoresService(await ChoresRepository.open(db), {
    now: Date.now, id: randomUUID, cwd: (id) => join(workspaceRoot(), ".concordia-chores", id), isBlocked,
    execute: executeChoreCli,
    logError: (error) => log.error({ err: error }, "chore operation failed"),
    launchRefusal: (origin) => personalContractLaunchRefusal(origin),
    continue: async (run, origin) => {
      if (!run.spawn_id) return { ok: false, error: "継続起動IDがありません。" };
      // Preparation failures are known not to have launched anything.
      try {
        await mkdir(run.cwd, { recursive: true });
        await writeFile(join(run.cwd, "continuation.md"), [
          "# 雑務からの継続", "依頼者がContinueを押しました。以下の元依頼・結果を確認して、続きを対話で進めてください。",
          "## 元の依頼", run.prompt, "## 実行結果（ツール出力）", run.output,
          "## エラー", run.error ?? "なし", `雑務ID: ${run.id}`,
        ].join("\n\n"), "utf8");
      } catch (error) { return { ok: false, error: String(error) }; }
      recordPendingDelegationSpawn({ cwd: run.cwd, spawnId: run.spawn_id, callName: "chore-continue" });
      const result = await spawnSession({ provider: run.provider, origin, cwd: run.cwd, cwdProvided: true,
        spawnId: run.spawn_id, title: "雑務の続き", args: ["continuation.mdを読み、元の雑務の続きを進めてください。"] });
      if (!result.ok) forgetPendingDelegationSpawnBySpawnId(run.spawn_id);
      return result.ok ? { ok: true } : result;
    },
  });
  // 前の回が終わっていなければ次の回は飛ばす (DB を待つ間に回が重ならないように)。
  let ticking = false;
  const timer = setInterval(() => {
    if (ticking) return;
    ticking = true;
    void service.tick()
      .catch((error: unknown) => { log.error({ err: error }, "chore queue tick failed"); })
      .finally(() => { ticking = false; });
  }, 2_000);
  timer.unref();
  return { service, stop: async () => { clearInterval(timer); await service.stop(); } };
}
