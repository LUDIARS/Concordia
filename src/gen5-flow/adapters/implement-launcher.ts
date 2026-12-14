/**
 * Actio のタスクを実装させる Cc のセッションを起こす (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-09)。
 *
 * 作業ツリーはプロジェクトの本体 checkout から作り (ローカル main 起点、 新しいブランチ)、 Cc の通常の
 * セッション起動 (spawnSession) で起こす。 起点は Cc の自動処理なので `self-automation`。 T9a は worktree を
 * 作る前に確かめる (断られる起動のために作業ツリーを残さない)。
 */
import { interactiveSpawnEnvironment } from "../../control/interactive-spawn-env.js";
import { forgetPendingDelegationSpawnBySpawnId, recordPendingDelegationSpawn } from "../../control/pending-delegation-spawns.js";
import { prepareSpawnTarget } from "../../control/spawn-target.js";
import { spawnSession } from "../../control/spawner.js";
import { PERSONAL_CONTRACT_REFUSED, personalContractLaunchRefusal } from "../../personal-contract/launch-origin.js";
import { randomUUID } from "node:crypto";
import type { Gen5EnabledProject, Gen5ImplementLauncher, Gen5ImplementLaunchResult, Gen5ImplementRequest } from "../application/driver-ports.js";

export class SessionGen5ImplementLauncher implements Gen5ImplementLauncher {
  constructor(private readonly deps: {
    writePrompt: (prompt: string) => Promise<string>;
    /** 費用の停止中などで起こせないときは false (再試行する)。 */
    canLaunch: () => boolean;
    baseBranch?: string;
  }) {}

  async launch(project: Gen5EnabledProject, request: Gen5ImplementRequest): Promise<Gen5ImplementLaunchResult> {
    const refusal = personalContractLaunchRefusal("self-automation", request.personalProduct);
    if (refusal) return { ok: false, kind: "refused", reason: refusal };
    if (!project.repoPath) return { ok: false, kind: "invalid", reason: "プロジェクトの本体 checkout (repo_path) が登録にありません" };
    if (!this.deps.canLaunch()) return { ok: false, kind: "unavailable", reason: "いまはセッションを起こせません (費用の停止中など)" };
    const target = await prepareSpawnTarget({
      cwd: project.repoPath,
      branch: request.branch,
      baseRef: `refs/heads/${this.deps.baseBranch ?? "main"}`,
      requireNewBranch: true,
      worktree: true,
    });
    if (!target.ok || !target.cwd || !target.worktree_created) {
      return { ok: false, kind: "invalid", reason: `作業ツリーを作れませんでした (${request.branch})` };
    }
    const spawnId = randomUUID();
    const promptFile = await this.deps.writePrompt(request.prompt);
    recordPendingDelegationSpawn({
      cwd: target.cwd, spawnId, branch: target.branch, callName: "gen5-implement",
      project: project.name, startupInjectText: request.prompt,
    });
    const result = await spawnSession({
      provider: "claude", origin: "self-automation", personalProduct: request.personalProduct,
      cwd: target.cwd, cwdProvided: true, spawnId, title: `Gen5 ${project.code}`,
      env: interactiveSpawnEnvironment("claude", promptFile),
    });
    if (result.ok) return { ok: true, branch: target.branch ?? request.branch };
    forgetPendingDelegationSpawnBySpawnId(spawnId);
    const reason = result.error ?? "セッションの起動に失敗しました";
    return reason.startsWith(PERSONAL_CONTRACT_REFUSED)
      ? { ok: false, kind: "refused", reason }
      : { ok: false, kind: "unavailable", reason };
  }
}
