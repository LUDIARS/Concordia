/**
 * 廃止フレーム (RETIRED_FRAME_TYPES) を受けたときの通知判定 (純関数 + 接続ごとの状態)。
 *
 * 古い拠点は廃止フレーム (例: 旧 usage-report) を周期的に送り続けるので、 毎回ログに出すと埋まる。
 * 1 接続につき拠点 ID × フレーム種別ごとに 1 回だけ「拠点の更新が必要」と知らせる。 値は扱わない。
 */
import { RETIRED_FRAME_TYPES } from "./protocol.js";

export type RetiredFrameType = (typeof RETIRED_FRAME_TYPES)[number];

const retired = new Set<string>(RETIRED_FRAME_TYPES);

export function isRetiredFrameType(type: string): type is RetiredFrameType {
  return retired.has(type);
}

/** 接続ごとに 1 つ作る。 shouldNotify は初回だけ true を返す。 */
export function createRetiredFrameNotice(): { shouldNotify(siteId: string, type: RetiredFrameType): boolean } {
  const notified = new Set<string>();
  return {
    shouldNotify(siteId, type) {
      const key = `${siteId}\u0000${type}`;
      if (notified.has(key)) return false;
      notified.add(key);
      return true;
    },
  };
}
