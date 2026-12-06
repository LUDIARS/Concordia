import type { NumberedMigration } from "./migrator.js";

/**
 * 止めたプロファイリング機能が集めたデータを消す (spec/data/log-retention.md §5)。
 *
 * - 発言・リアクションをした人を名簿へ自動登録していた行: 役職が既定の `staff` のままで、
 *   管理者がメモを書いていない行 (`note = ''`) を自動登録分とみなして消す。 管理職・役員や、
 *   メモ付きで管理者が手で残した行は残す。
 * - 発言者の表示名レジストリ `participants` は書き手が無くなったので全行を消す (表は空で残す)。
 * - 公開コードからの技術レベル推定 (migration 171 で足した列) は値を空に戻す。 列は凍結済み
 *   migration の一部なので消さない。 既定値が `''` の列は `''`、 時刻は NULL にする。
 *
 * あわせて、 個人データの消去を実行した記録の表 `privacy_erasure_log` を作る。 中身は種別・platform・
 * 件数だけで、 本文や platform のユーザー ID は持たない (spec/data/log-retention.md §4.3)。
 */
export const profileDataPurgeMigration: NumberedMigration = {
  version: 173,
  name: "profile-data-purge",
  source: "delete auto-registered staff rows, participants rows and requester skill assessments; privacy_erasure_log v1",
  up(db) {
    db.exec(`CREATE TABLE privacy_erasure_log (
      id          INTEGER PRIMARY KEY AUTOINCREMENT,
      kind        TEXT NOT NULL CHECK (kind IN ('person_erase', 'message_delete')),
      platform    TEXT NOT NULL,
      counts_json TEXT NOT NULL,
      created_at  INTEGER NOT NULL
    );
    CREATE INDEX idx_privacy_erasure_log_created ON privacy_erasure_log(created_at);`);
    db.exec(`DELETE FROM staff_members WHERE role = 'staff' AND note = ''`);
    db.exec(`DELETE FROM participants`);
    const columns = new Set(
      (db.prepare("PRAGMA table_info(requester_profiles)").all() as Array<{ name: string }>).map((column) => column.name),
    );
    const textColumns = [
      "github_url",
      "portfolio_url",
      "assessed_level",
      "assessment_strengths",
      "assessment_concerns",
      "assessment_ai_assistance",
      "assessment_basis",
      "assessment_source",
    ].filter((name) => columns.has(name));
    const assignments = textColumns.map((name) => `${name} = ''`);
    if (columns.has("assessed_at")) assignments.push("assessed_at = NULL");
    if (assignments.length > 0) db.exec(`UPDATE requester_profiles SET ${assignments.join(", ")}`);
  },
};
