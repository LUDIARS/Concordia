/**
 * 仕様の変更案を Praeforma へ同期する (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-04「仕様の同期」)。
 *
 * GUH-SPEC と同じ Praeforma の口 (PraeformaSpecClient: spec-fragments → spec-versions/reconstructions) を使い、
 * 書き込みはローカルモードの Origin 規則に合わせて loopback origin を付ける (LoopbackServiceHttp)。
 * 断片の保存と再構築案の作成の両方が済んだら成功。 どちらかが済まなければ失敗 (呼び手は中継せず保留にする)。
 * 再構築案の採否 (decide) は人の判断なので、 ここでは待たない。
 */
import type { PraeformaSpecPort } from "../../glab-unity-hub/application/ports.js";
import type { Gen5SpecSyncPort, Gen5SpecSyncResult } from "../application/driver-ports.js";

const REASON_MAX = 300;

export class PraeformaGen5SpecSync implements Gen5SpecSyncPort {
  constructor(private readonly praeforma: Pick<PraeformaSpecPort, "createFragment" | "requestReconstruction">) {}

  async sync(praeformaProject: string, input: { sourceEventId: string; content: string }): Promise<Gen5SpecSyncResult> {
    let fragmentId: string;
    try {
      fragmentId = (await this.praeforma.createFragment(praeformaProject, input)).fragmentId;
    } catch (error) {
      return { ok: false, reason: `仕様の断片を保存できませんでした: ${message(error)}` };
    }
    const reconstruction = await this.praeforma.requestReconstruction(praeformaProject);
    if (reconstruction.reconstructionId === null) {
      return { ok: false, reason: `再構築案を作れませんでした: ${reconstruction.reason.slice(0, REASON_MAX)}` };
    }
    return { ok: true, fragmentId, reconstructionId: reconstruction.reconstructionId, changeCount: reconstruction.changeCount };
  }
}

function message(error: unknown): string {
  return (error instanceof Error ? error.message : "unknown").slice(0, REASON_MAX);
}
