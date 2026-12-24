/**
 * Grok を起こした時刻の控え。画面を開かない委託には子セッションが無いので、依頼文のファイルの隣に置く。
 * 起こしたプロセス (本体か workflow-worker) と、照会を受けるプロセスが違っても読める。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import { readFile, rm, writeFile } from "node:fs/promises";

export function startedMarkerPath(promptPath: string): string {
  return promptPath.replace(/\.md$/i, "") + ".started.json";
}

export async function writeStartedMarker(promptPath: string, startedAt: number): Promise<void> {
  await writeFile(startedMarkerPath(promptPath), JSON.stringify({ started_at: startedAt }), "utf8");
}

export async function removeStartedMarker(promptPath: string): Promise<void> {
  await rm(startedMarkerPath(promptPath), { force: true });
}

/** 起こした時刻 (epoch ミリ秒)。待ち行列にいる間や、控えが無いときは null。 */
export async function readStartedMarker(promptPath: string): Promise<number | null> {
  try {
    const value = (JSON.parse(await readFile(startedMarkerPath(promptPath), "utf8")) as { started_at?: unknown }).started_at;
    return typeof value === "number" && Number.isFinite(value) ? value : null;
  } catch {
    return null;
  }
}
