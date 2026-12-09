/**
 * GLab-UnityHub が所有する保管庫 (トークン・監査・カリオペ・仕様下書き) の読み書き。
 *
 * Concordia 本体の DB とは別ファイル (hub-db.ts)。 拡張モジュールのデータはモジュールが持ち、 モジュールを外しても
 * 本体のスキーマが変わらないようにする。 Discord コマンド (Bot のプロセス) と Hub worker (別プロセス) が同じファイルを
 * WAL で共有する。 DB は非同期の口 (spec/design/db-port.md) で触る。
 *
 * 平文トークンは保存しない (SHA-256 だけ)。 監査の IP は末尾マスク済みの値だけ受ける。 監査は呼ぶ側を待たせず、
 * 書き込みを順に流す (`record`)。 止めるときは `close` が流し終えてから閉じる。
 *
 * 時刻は ISO 8601 の文字列で、 書く前に形を確かめる (`canonicalIso`。 文字列の大小で比べるため)。
 *
 * @implements spec/feature/glab-unity-hub.md §1 / §2 (GUH-STORE)
 */

import { queryOne } from "../../db/port/db-port.js";
import type { DbPort } from "../../db/port/types.js";
import type { StoredToken } from "../domain/token-policy.js";
import type { CalliopeProduct } from "../domain/calliope-product.js";
import type { PullRequestEvent, SpecDraftStatus } from "../domain/spec-draft.js";
import type {
  AuditEntry,
  AuditLog,
  CalliopeStore,
  SpecDraftRecord,
  SpecDraftStore,
  SpecJob,
  TokenStore,
} from "../application/ports.js";
import { canonicalIso, canonicalIsoOrNull } from "./hub-db.js";

export { openGlabUnityHubDb } from "./hub-db.js";

/** 取り出したまま終わらなかったジョブを拾い直すまでの時間。 */
const STALE_CLAIM_MS = 10 * 60 * 1000;

type Row = Record<string, unknown>;

function text(value: unknown): string {
  return typeof value === "string" ? value : String(value ?? "");
}

function nullable(value: unknown): string | null {
  return value === null || value === undefined ? null : String(value);
}

function tokenOf(row: Row): StoredToken {
  return {
    id: text(row.id),
    tokenHash: text(row.token_hash),
    displayPrefix: text(row.display_prefix),
    discordUserId: text(row.discord_user_id),
    guildId: text(row.guild_id),
    label: nullable(row.label),
    createdAt: text(row.created_at),
    expiresAt: text(row.expires_at),
    lastUsedAt: nullable(row.last_used_at),
    revokedAt: nullable(row.revoked_at),
  };
}

function draftOf(row: Row): SpecDraftRecord {
  return {
    id: text(row.id),
    project: text(row.project),
    repo: text(row.repo),
    prNumber: Number(row.pr_number),
    prUrl: text(row.pr_url),
    headSha: text(row.head_sha),
    title: text(row.title),
    praeformaProjectId: text(row.praeforma_project_id),
    fragmentId: nullable(row.fragment_id),
    reconstructionId: nullable(row.reconstruction_id),
    status: text(row.status) as SpecDraftStatus,
    body: text(row.body),
    reviewedBy: nullable(row.reviewed_by),
    reviewComment: nullable(row.review_comment),
    createdAt: text(row.created_at),
    updatedAt: text(row.updated_at),
  };
}

export interface SqliteGlabUnityStoreOptions {
  readonly clock?: () => Date;
  /** 監査を書けなかったとき (本文・ID は渡さない)。 */
  readonly onAuditError?: (message: string) => void;
}

export class SqliteGlabUnityStore implements TokenStore, AuditLog, CalliopeStore, SpecDraftStore {
  private readonly clock: () => Date;
  private readonly onAuditError: (message: string) => void;
  private auditQueue: Promise<void> = Promise.resolve();

  constructor(private readonly db: DbPort, options: SqliteGlabUnityStoreOptions = {}) {
    this.clock = options.clock ?? (() => new Date());
    this.onAuditError = options.onAuditError ?? (() => undefined);
  }

  /** 監査の書き込みを流し終えてから閉じる。 */
  async close(): Promise<void> {
    await this.flushAudit();
    await this.db.close();
  }

  async insert(token: StoredToken): Promise<void> {
    await this.db.exec(`INSERT INTO glab_unity_tokens
      (id, token_hash, display_prefix, discord_user_id, guild_id, label, created_at, expires_at, last_used_at, revoked_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, [
      token.id, token.tokenHash, token.displayPrefix, token.discordUserId, token.guildId, token.label,
      canonicalIso(token.createdAt), canonicalIso(token.expiresAt), canonicalIsoOrNull(token.lastUsedAt), canonicalIsoOrNull(token.revokedAt),
    ]);
  }

  async findByHash(hash: string): Promise<StoredToken | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM glab_unity_tokens WHERE token_hash = ?", [hash]);
    return row ? tokenOf(row) : null;
  }

  async listByUser(discordUserId: string): Promise<StoredToken[]> {
    return (await this.db.query<Row>("SELECT * FROM glab_unity_tokens WHERE discord_user_id = ? ORDER BY created_at", [discordUserId]))
      .map(tokenOf);
  }

  async revoke(id: string, at: string): Promise<boolean> {
    return (await this.db.exec("UPDATE glab_unity_tokens SET revoked_at = ? WHERE id = ? AND revoked_at IS NULL", [canonicalIso(at), id]))
      .changes > 0;
  }

  async touch(id: string, at: string): Promise<void> {
    await this.db.exec("UPDATE glab_unity_tokens SET last_used_at = ? WHERE id = ?", [canonicalIso(at), id]);
  }

  async revokedSince(since: string): Promise<string[]> {
    return (await this.db.query<Row>("SELECT id FROM glab_unity_tokens WHERE revoked_at IS NOT NULL AND revoked_at > ?", [canonicalIso(since)]))
      .map((row) => text(row.id));
  }

  /** `since` 以降に期限が来たトークン (接続中のものを切る)。 */
  async expiredBetween(since: string, until: string): Promise<string[]> {
    return (await this.db.query<Row>("SELECT id FROM glab_unity_tokens WHERE expires_at > ? AND expires_at <= ?",
      [canonicalIso(since), canonicalIso(until)])).map((row) => text(row.id));
  }

  /** 監査を 1 件積む。 書き込みは順に流し、 呼ぶ側は待たない (時刻は呼んだ時点)。 */
  record(entry: AuditEntry): void {
    const at = this.clock().toISOString();
    const values = [
      at, entry.kind, entry.tokenId, entry.discordUserId, entry.country, entry.ip,
      entry.operation.slice(0, 120), entry.result.slice(0, 120), entry.detail?.slice(0, 500) ?? null,
    ];
    this.auditQueue = this.auditQueue.then(async () => {
      await this.db.exec(`INSERT INTO glab_unity_audit (at, kind, token_id, discord_user_id, country, ip, operation, result, detail)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`, values);
    }).catch((error: unknown) => {
      this.onAuditError(`glab unity audit write failed: ${error instanceof Error ? error.name : "error"}`);
    });
  }

  /** 積んだ監査を書き終えるまで待つ。 */
  flushAudit(): Promise<void> {
    return this.auditQueue;
  }

  async load(project: string): Promise<CalliopeProduct | null> {
    const row = await queryOne<Row>(this.db, "SELECT payload FROM glab_unity_calliope WHERE project = ?", [project]);
    if (!row) return null;
    try {
      return JSON.parse(text(row.payload)) as CalliopeProduct;
    } catch {
      return null;
    }
  }

  async save(product: CalliopeProduct): Promise<void> {
    await this.db.exec(`INSERT INTO glab_unity_calliope (project, payload, generated_at) VALUES (?, ?, ?)
      ON CONFLICT(project) DO UPDATE SET payload = excluded.payload, generated_at = excluded.generated_at`,
    [product.project, JSON.stringify(product), product.generatedAt]);
  }

  async enqueueJob(event: PullRequestEvent, at: string): Promise<boolean> {
    return (await this.db.exec(`INSERT INTO glab_unity_spec_jobs (repo, pr_number, head_sha, pr_url, title, draft, enqueued_at)
      VALUES (?, ?, ?, ?, ?, ?, ?) ON CONFLICT DO NOTHING`,
    [event.repo, event.number, event.headSha, event.url, event.title, event.draft ? 1 : 0, canonicalIso(at)])).changes > 0;
  }

  /** 未着手か、 取り出してから 10 分を過ぎたジョブを 1 件取り出す (書き込みのロックで 1 つの取り手だけが取る)。 */
  async claimJob(at: string): Promise<SpecJob | null> {
    const staleBefore = new Date(Date.parse(canonicalIso(at)) - STALE_CLAIM_MS).toISOString();
    const row = await this.db.transaction(async (tx) => {
      const found = await queryOne<Row>(tx, `SELECT * FROM glab_unity_spec_jobs
        WHERE done_at IS NULL AND (claimed_at IS NULL OR claimed_at < ?) ORDER BY id LIMIT 1`, [staleBefore]);
      if (!found) return null;
      await tx.exec("UPDATE glab_unity_spec_jobs SET claimed_at = ? WHERE id = ?", [at, Number(found.id)]);
      return found;
    }, { mode: "write" });
    if (!row) return null;
    return {
      jobId: Number(row.id), repo: text(row.repo), number: Number(row.pr_number), headSha: text(row.head_sha),
      url: text(row.pr_url), title: text(row.title), draft: Number(row.draft) === 1,
    };
  }

  async finishJob(jobId: number, at: string, error: string | null): Promise<void> {
    await this.db.exec("UPDATE glab_unity_spec_jobs SET done_at = ?, error = ? WHERE id = ?", [canonicalIso(at), error, jobId]);
  }

  async saveDraft(draft: SpecDraftRecord): Promise<void> {
    await this.db.exec(`INSERT INTO glab_unity_spec_drafts
      (id, project, repo, pr_number, pr_url, head_sha, title, praeforma_project_id, fragment_id, reconstruction_id,
       status, body, reviewed_by, review_comment, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT DO NOTHING`, [
      draft.id, draft.project, draft.repo, draft.prNumber, draft.prUrl, draft.headSha, draft.title, draft.praeformaProjectId,
      draft.fragmentId, draft.reconstructionId, draft.status, draft.body, draft.reviewedBy, draft.reviewComment,
      canonicalIso(draft.createdAt), canonicalIso(draft.updatedAt),
    ]);
  }

  async listDrafts(project: string): Promise<SpecDraftRecord[]> {
    return (await this.db.query<Row>("SELECT * FROM glab_unity_spec_drafts WHERE project = ? ORDER BY updated_at DESC LIMIT 200", [project]))
      .map(draftOf);
  }

  async getDraft(id: string): Promise<SpecDraftRecord | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM glab_unity_spec_drafts WHERE id = ?", [id]);
    return row ? draftOf(row) : null;
  }

  async updateDraft(
    id: string,
    patch: Partial<Pick<SpecDraftRecord, "status" | "reviewedBy" | "reviewComment" | "updatedAt" | "reconstructionId">>,
  ): Promise<void> {
    const columns: Record<string, string> = {
      status: "status", reviewedBy: "reviewed_by", reviewComment: "review_comment", updatedAt: "updated_at", reconstructionId: "reconstruction_id",
    };
    const entries = Object.entries(patch).filter(([key, value]) => value !== undefined && columns[key]);
    if (entries.length === 0) return;
    const values = entries.map(([key, value]) => (key === "updatedAt" ? canonicalIso(String(value)) : value as string | null));
    const sets = entries.map(([key]) => `${columns[key]} = ?`).join(", ");
    await this.db.exec(`UPDATE glab_unity_spec_drafts SET ${sets} WHERE id = ?`, [...values, id]);
  }
}
