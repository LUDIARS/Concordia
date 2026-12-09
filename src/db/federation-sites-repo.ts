/**
 * federation_sites — 連合拠点 (本設計の「子会社」) の登録簿。本社側で保持する。
 *
 * 用語: 既存の subsidiary (外部サーバへの出張所 Bot) とは別概念なので
 * site / federation_* を用いる (spec/plan/multi-site-federation.md 用語衝突の注意)。
 *
 * トークンは secret-box で at-rest 暗号化して保存する (平文保存しない)。
 * 平文トークンは登録 API のレスポンスで一度だけ返し、以後は照合のみ。
 */

import { randomBytes } from "node:crypto";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import type { SecretBox } from "../shared/secret-box.js";
import { secureValuesMatch } from "../shared/secure-compare.js";

export type FederationSiteStatus = "active" | "revoked";

export interface FederationSiteRow {
  site_id: string;
  name: string | null;
  token_enc: string;
  status: FederationSiteStatus;
  created_at: number;
  revoked_at: number | null;
  last_connected_at: number | null;
  last_seen_at: number | null;
  site_version: string | null;
  platform?: "win32" | "darwin" | null;
  villa_pc_id: string | null;
  /** JSON array in SQLite; repo boundary returns decoded guild ids. */
  departments: string[];
}

export interface FederationSitesRepo {
  /**
   * 拠点の一覧と 1 件の読み取りは、 表の写しから同期で返す (Discord の発言の振り分けなど同期の判定から呼ばれる)。
   * 拠点を書くのは本社 (core) のこのプロセスだけで、 自分の書き込みはコミットの後に写しへ当てる。
   * `last_seen_at` は死活の更新 (`touchSeen`) では写しへ当てないので、 表示の一覧は `listCurrent` で DB を読む。
   */
  list(): FederationSiteRow[];
  find(siteId: string): FederationSiteRow | null;
  /** 写しを読み込み終えたら resolve する。 起動の流れはこれを待ってから使う。 */
  readonly ready: Promise<void>;
  /** DB を読み直して写しを入れ替え、 その一覧を返す。 */
  listCurrent(): Promise<FederationSiteRow[]>;
  /** 登録 + トークン発行。戻り値の token は平文 (この一度しか得られない)。既存 ID は throw。 */
  create(input: { siteId: string; name?: string | null }): Promise<{ row: FederationSiteRow; token: string }>;
  /** トークン照合 (定数時間)。revoked / 未登録 / 復号失敗は false。 写しではなく DB の行で照合する。 */
  verifyToken(siteId: string, supplied: string): Promise<boolean>;
  revoke(siteId: string): Promise<boolean>;
  touchConnected(siteId: string, siteVersion: string | null, platform?: "win32" | "darwin" | null): Promise<void>;
  touchSeen(siteId: string): Promise<void>;
  setDepartments(siteId: string, departments: readonly string[]): Promise<boolean>;
  setVillaPcId(siteId: string, villaPcId: string | null): Promise<boolean>;
}

type StoredSiteRow = Omit<FederationSiteRow, "departments"> & { departments: string };

export function makeFederationSitesRepo(
  db: DbQueryable,
  secretBox: SecretBox,
  nowSec: () => number = () => Math.floor(Date.now() / 1000),
): FederationSitesRepo {
  const decodeRow = (row: StoredSiteRow): FederationSiteRow => ({
    ...row,
    departments: decodeDepartments(row.departments),
  });
  let rows: FederationSiteRow[] = [];
  /** 読み直しの順番。 後から始めた読み直しの結果を、 先に始めた遅い読み直しで上書きしない。 */
  let refreshSeq = 0;
  let appliedSeq = 0;
  const refresh = async (): Promise<FederationSiteRow[]> => {
    const seq = ++refreshSeq;
    const fresh = (await db.query<StoredSiteRow>("SELECT * FROM federation_sites ORDER BY created_at, site_id")).map(decodeRow);
    if (seq >= appliedSeq) {
      appliedSeq = seq;
      rows = fresh;
    }
    return fresh;
  };
  const findRow = async (siteId: string): Promise<FederationSiteRow | null> => {
    const row = await queryOne<StoredSiteRow>(db, "SELECT * FROM federation_sites WHERE site_id = ?", [siteId]);
    return row ? decodeRow(row) : null;
  };
  const ready = refresh().then(() => undefined);
  // 待つ側 (起動の流れ) には失敗のまま届く。 待たずに作っただけの所で未処理の拒否にしない。
  ready.catch(() => undefined);

  return {
    ready,
    list() {
      return rows.map((row) => ({ ...row, departments: [...row.departments] }));
    },
    find(siteId) {
      const row = rows.find((candidate) => candidate.site_id === siteId);
      return row ? { ...row, departments: [...row.departments] } : null;
    },
    listCurrent: refresh,
    async create(input) {
      const token = randomBytes(32).toString("base64url");
      await db.exec(
        `INSERT INTO federation_sites (site_id, name, token_enc, status, created_at)
         VALUES (?, ?, ?, 'active', ?)`,
        [input.siteId, input.name ?? null, secretBox.encrypt(token), nowSec()],
      );
      await refresh();
      return { row: (await findRow(input.siteId)) as FederationSiteRow, token };
    },
    async verifyToken(siteId, supplied) {
      const row = await findRow(siteId);
      if (!row || row.status !== "active") return false;
      let expected: string;
      try {
        expected = secretBox.decrypt(row.token_enc);
      } catch {
        return false;
      }
      return secureValuesMatch(expected, supplied);
    },
    async revoke(siteId) {
      const result = await db.exec(
        "UPDATE federation_sites SET status = 'revoked', revoked_at = ? WHERE site_id = ? AND status = 'active'",
        [nowSec(), siteId],
      );
      if (result.changes > 0) await refresh();
      return result.changes > 0;
    },
    async touchConnected(siteId, siteVersion, platform) {
      const now = nowSec();
      await db.exec(
        "UPDATE federation_sites SET last_connected_at = ?, last_seen_at = ?, site_version = ?, platform = ? WHERE site_id = ?",
        [now, now, siteVersion, platform ?? null, siteId],
      );
      await refresh();
    },
    async touchSeen(siteId) {
      await db.exec("UPDATE federation_sites SET last_seen_at = ? WHERE site_id = ?", [nowSec(), siteId]);
    },
    async setDepartments(siteId, departments) {
      const result = await db.exec("UPDATE federation_sites SET departments = ? WHERE site_id = ?",
        [JSON.stringify([...new Set(departments)]), siteId]);
      if (result.changes > 0) await refresh();
      return result.changes > 0;
    },
    async setVillaPcId(siteId, villaPcId) {
      const result = await db.exec("UPDATE federation_sites SET villa_pc_id = ? WHERE site_id = ?", [villaPcId, siteId]);
      if (result.changes > 0) await refresh();
      return result.changes > 0;
    },
  };
}

function decodeDepartments(value: string): string[] {
  try {
    const parsed = JSON.parse(value);
    return Array.isArray(parsed) ? [...new Set(parsed.filter((item): item is string => typeof item === "string"))] : [];
  } catch {
    return [];
  }
}
