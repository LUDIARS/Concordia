/**
 * 撤去した経路が DB に残した個人契約の利用枠 (プラン・使用率・リセット時刻) を消す。
 *
 * 2026-12-06 (別アカウント方針レビュー C1・C2):
 * - C2: 旧本社は拠点から届いた週間使用量を schema_meta の `federation.hq.site_usage` に保存していた。
 * - C1: Claude Code の資格情報ファイル経由で取った Claude の利用枠を cost_limit_samples
 *   (provider = UNSOURCED_LIMIT_PROVIDERS) に記録していた。
 *
 * DB を開くたびに呼ぶ (残っていなければ DELETE が 0 件で終わるだけ。 冪等)。 スキーマは変えないので
 * 番号付き migration にはしない (台帳の凍結と並行ブランチの番号衝突を避ける)。
 *
 * 消した値が SQLite の空きページや WAL に残らないよう、 この接続だけ secure_delete を有効にして
 * 消し (消した領域を 0 で上書きする)、 1 件以上消したときは WAL を checkpoint して切り詰める。
 * VACUUM は DB 全体を書き直して起動を長く止めるので自動ではかけない (運用手順は spec に書く)。
 */
import type Database from "better-sqlite3";
import { UNSOURCED_LIMIT_PROVIDERS } from "../cost/unsourced-limit-providers.js";

export const RETIRED_HQ_SITE_USAGE_KEY = "federation.hq.site_usage";

export interface RetiredPersonalUsagePurgeResult {
  siteUsageRows: number;
  limitSampleRows: number;
  /** WAL の checkpoint が他の読み手に阻まれず最後まで済んだか。 何も消さなかったときは null。 */
  walCheckpointed: boolean | null;
}

export function purgeRetiredPersonalUsage(db: Database.Database): RetiredPersonalUsagePurgeResult {
  const previousSecureDelete = Number(db.pragma("secure_delete", { simple: true }));
  db.pragma("secure_delete = ON");
  let siteUsageRows = 0;
  let limitSampleRows = 0;
  try {
    db.transaction(() => {
      siteUsageRows = db.prepare(`DELETE FROM schema_meta WHERE key = ?`).run(RETIRED_HQ_SITE_USAGE_KEY).changes;
      const placeholders = UNSOURCED_LIMIT_PROVIDERS.map(() => "?").join(", ");
      limitSampleRows = db
        .prepare(`DELETE FROM cost_limit_samples WHERE provider IN (${placeholders})`)
        .run(...UNSOURCED_LIMIT_PROVIDERS).changes;
    })();
  } finally {
    db.pragma(`secure_delete = ${previousSecureDelete === 1 ? "ON" : previousSecureDelete === 2 ? "FAST" : "OFF"}`);
  }
  if (siteUsageRows + limitSampleRows === 0) return { siteUsageRows, limitSampleRows, walCheckpointed: null };
  const [checkpoint] = db.pragma("wal_checkpoint(TRUNCATE)") as Array<{ busy: number }>;
  return { siteUsageRows, limitSampleRows, walCheckpointed: checkpoint ? checkpoint.busy === 0 : true };
}
