/**
 * 端末の鍵 (owner_device_keys) の永続リポジトリ。
 *
 * - 保存するのは SHA-256 ハッシュのみ (平文は受け取らない)。
 * - DB 読み書き失敗時はすべて OwnerDeviceKeyUnavailableError を投げ、fail-closed で断る。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import {
  OwnerDeviceKeyUnavailableError,
  type OwnerDeviceKeyRecord,
} from "./device-key-domain.js";

interface OwnerDeviceKeyRow {
  id: string;
  name: string;
  key_hash: string;
  issued_at: number | string;
  revoked_at: number | string | null;
  last_used_at: number | string | null;
}

const SELECT_COLUMNS = "id, name, key_hash, issued_at, revoked_at, last_used_at";

function toRecord(row: OwnerDeviceKeyRow): OwnerDeviceKeyRecord {
  return {
    id: row.id,
    name: row.name,
    key_hash: row.key_hash,
    issued_at: Number(row.issued_at),
    revoked_at: row.revoked_at === null || row.revoked_at === undefined ? null : Number(row.revoked_at),
    last_used_at: row.last_used_at === null || row.last_used_at === undefined ? null : Number(row.last_used_at),
  };
}

function wrapUnavailable(operation: string, err: unknown): never {
  if (err instanceof OwnerDeviceKeyUnavailableError) throw err;
  throw new OwnerDeviceKeyUnavailableError(`owner_device_keys ${operation} failed`, { cause: err });
}

export interface OwnerDeviceKeysStore {
  list(): Promise<OwnerDeviceKeyRecord[]>;
  insert(record: OwnerDeviceKeyRecord): Promise<OwnerDeviceKeyRecord>;
  findById(id: string): Promise<OwnerDeviceKeyRecord | null>;
  revoke(id: string, revokedAt: number): Promise<OwnerDeviceKeyRecord | null>;
  touchLastUsed(id: string, lastUsedAt: number): Promise<void>;
}

export class OwnerDeviceKeysRepository implements OwnerDeviceKeysStore {
  constructor(private readonly db: DbQueryable) {}

  async list(): Promise<OwnerDeviceKeyRecord[]> {
    try {
      const rows = await this.db.query<OwnerDeviceKeyRow>(
        `SELECT ${SELECT_COLUMNS} FROM owner_device_keys ORDER BY issued_at DESC, id ASC`,
      );
      return rows.map(toRecord);
    } catch (err) {
      wrapUnavailable("list", err);
    }
  }

  async insert(record: OwnerDeviceKeyRecord): Promise<OwnerDeviceKeyRecord> {
    try {
      await this.db.exec(
        `INSERT INTO owner_device_keys (id, name, key_hash, issued_at, revoked_at, last_used_at)
         VALUES (?, ?, ?, ?, ?, ?)`,
        [
          record.id,
          record.name,
          record.key_hash,
          record.issued_at,
          record.revoked_at,
          record.last_used_at,
        ],
      );
      const inserted = await this.findById(record.id);
      if (!inserted) {
        throw new OwnerDeviceKeyUnavailableError("owner_device_keys row missing after insert");
      }
      return inserted;
    } catch (err) {
      wrapUnavailable("insert", err);
    }
  }

  async findById(id: string): Promise<OwnerDeviceKeyRecord | null> {
    try {
      const row = await queryOne<OwnerDeviceKeyRow>(
        this.db,
        `SELECT ${SELECT_COLUMNS} FROM owner_device_keys WHERE id = ?`,
        [id],
      );
      return row ? toRecord(row) : null;
    } catch (err) {
      wrapUnavailable("findById", err);
    }
  }

  async revoke(id: string, revokedAt: number): Promise<OwnerDeviceKeyRecord | null> {
    try {
      const res = await this.db.exec(
        `UPDATE owner_device_keys
         SET revoked_at = COALESCE(revoked_at, ?)
         WHERE id = ?`,
        [Math.floor(revokedAt), id],
      );
      if (res.changes === 0) return null;
      return await this.findById(id);
    } catch (err) {
      wrapUnavailable("revoke", err);
    }
  }

  async touchLastUsed(id: string, lastUsedAt: number): Promise<void> {
    try {
      await this.db.exec(
        `UPDATE owner_device_keys SET last_used_at = ? WHERE id = ? AND revoked_at IS NULL`,
        [Math.floor(lastUsedAt), id],
      );
    } catch (err) {
      wrapUnavailable("touchLastUsed", err);
    }
  }
}
