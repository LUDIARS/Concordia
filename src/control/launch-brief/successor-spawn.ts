/**
 * 後継セッション (relictor / handover / リポ担当) の起動に、 依頼文ファイルを添える。
 *
 * 引き継ぎ資料は spawn の前に pending-relictor へ登録されているので、 spawn ID で引いて
 * 「登録後に inject するのと同じ文」をファイルへ書き、 env を付けて起動する。
 * 書けなくても起動は止めない (inject の経路が残り、 未着は配送の監視が拾う)。
 *
 * @implements spec/feature/launch-brief-delivery.md §1
 */

import { createChildLogger } from "../../shared/logger.js";
import { peekPendingRelictor } from "../pending-relictor.js";
import { spawnSession, type SpawnRequest, type SpawnResult } from "../spawner.js";
import { buildSuccessorBrief } from "../succession/successor-brief.js";
import { launchArgumentEnv } from "./launch-argument.js";
import { createLaunchBriefFiles, type LaunchBriefFiles } from "./prompt-file.js";

const log = createChildLogger("launch-brief");

/** spawn ID → 書いた一時ファイル。 子の登録で引き取る。 */
const staged = new Map<string, string>();

/** 子の登録時に呼ぶ。 引き取った側がファイルの後始末を持つ。 */
export function takeStagedLaunchBrief(spawnId: string | null): string | null {
  if (!spawnId) return null;
  const path = staged.get(spawnId) ?? null;
  staged.delete(spawnId);
  return path;
}

export function createSuccessorSpawn(ports: {
  spawn: (request: SpawnRequest) => Promise<SpawnResult>;
  files: LaunchBriefFiles;
  warn?: (message: string) => void;
}): (request: SpawnRequest) => Promise<SpawnResult> {
  const warn = ports.warn ?? ((message: string) => log.warn(message));
  return async (request) => {
    const spawnId = request.spawnId?.trim() || null;
    const pending = peekPendingRelictor(spawnId);
    if (!spawnId || !pending || request.provider !== "claude") return ports.spawn(request);
    let path: string;
    try {
      path = await ports.files.write(buildSuccessorBrief(pending.kind, pending.handoff).text);
    } catch (error) {
      warn(`launch brief file could not be written spawn=${spawnId}: ${(error as Error).message}`);
      return ports.spawn(request);
    }
    staged.set(spawnId, path);
    const discard = async (): Promise<void> => {
      staged.delete(spawnId);
      await ports.files.remove(path);
    };
    try {
      const result = await ports.spawn({
        ...request,
        env: { ...request.env, ...launchArgumentEnv(request.provider, path) },
      });
      if (!result.ok) await discard();
      return result;
    } catch (error) {
      await discard();
      throw error;
    }
  };
}

/** 本番の配線 (自動引き継ぎ・リポ担当・/handover・/relictor が共有する)。 */
export const spawnSuccessorSession = createSuccessorSpawn({ spawn: spawnSession, files: createLaunchBriefFiles() });
