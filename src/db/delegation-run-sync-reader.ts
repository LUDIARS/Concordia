/**
 * 委託の run を同期で読む口 (同期の表示面のための仮の口)。
 *
 * DelegationRepo は口 (DbPort) へ移って非同期になった。 一方でチャットの読みモデル
 * (getSessionRelayState など) は Discord / Slack の同期の呼び出しに広く使われており、
 * その置き換えは C-4 (チャットの worker) の範囲になる。 依頼窓口 (desk) のカードと Discord の
 * 同期の判定も同じ。 それまでの間、 それらが要る読み取りだけをここで同期のまま残す
 * (spec/design/db-port.md §8)。
 *
 * 口のトランザクションは DB 以外を await しないため、 ここの同期の読み取りが
 * 開いたトランザクションと重なることはない。
 *
 * SRP: delegation_runs の同期の読み取りだけ。 書き込みは持たない。
 */

import type Database from "better-sqlite3";
import type { DelegationRunRow } from "./delegation-repo.js";

export interface DelegationRunSyncReads {
  findRun(id: string): DelegationRunRow | null;
  listRunsByParentSession(parentSessionId: string, limit?: number): DelegationRunRow[];
  findRunByTriggeredBy(triggeredBy: string): DelegationRunRow | null;
  findRunByChildSession(childSessionId: string): DelegationRunRow | null;
}

export class DelegationRunSyncReader implements DelegationRunSyncReads {
  constructor(private readonly db: Database.Database) {}

  findRun(id: string): DelegationRunRow | null {
    return (this.db.prepare(`SELECT * FROM delegation_runs WHERE id = ?`).get(id) as DelegationRunRow | undefined) ?? null;
  }

  listRunsByParentSession(parentSessionId: string, limit = 100): DelegationRunRow[] {
    return this.db.prepare(
      `SELECT * FROM delegation_runs
       WHERE parent_session_id = ?
       ORDER BY created_at DESC LIMIT ?`,
    ).all(parentSessionId, limit) as DelegationRunRow[];
  }

  findRunByTriggeredBy(triggeredBy: string): DelegationRunRow | null {
    return (this.db.prepare(
      `SELECT * FROM delegation_runs WHERE triggered_by = ? ORDER BY created_at DESC LIMIT 1`,
    ).get(triggeredBy) as DelegationRunRow | undefined) ?? null;
  }

  findRunByChildSession(childSessionId: string): DelegationRunRow | null {
    return (this.db.prepare(
      `SELECT * FROM delegation_runs WHERE child_session_id = ? ORDER BY created_at DESC, rowid DESC LIMIT 1`,
    ).get(childSessionId) as DelegationRunRow | undefined) ?? null;
  }
}
