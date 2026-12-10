/**
 * 表示する委託 run に結び付きうる session だけを索引で引く (spec/plan/2026-11-21-cc-full-scan-elimination.md FS-13)。
 *
 * 以前は metadata への LIKE で sessions の全行 (上限 1000 行・metadata 約15MB) を読み、 JS で結び付けていた。
 * ここでは結び付けの規則 (DelegationRunSessionReadModel) は変えず、 その規則が見る候補だけを渡す。
 * 候補は次の和集合で、 どれも read model の判定と同じかそれより広い:
 *   (a) run.child_session_id の PK
 *   (b) metadata.delegation_run_id が表示 run の id のもの (idx_sessions_delegation_run)
 *   (c) delegation_run_id が無く、 call_name が一致し、 開始時刻が run 作成の ±10 分のもの
 *       (idx_sessions_delegation_call。 旧形式の結び付けを使う run の分だけ)
 */

import { dialectOf, type SqlDialect } from "./port/dialect.js";
import type { DbKind, DbQueryable } from "./port/types.js";
import type { SessionRow } from "../shared/types.js";

/** migration 155 の索引式と字句まで同じにする (式が違うと planner が索引を使わない)。 */
const DELEGATION_RUN_ID_EXPR = `(
        CASE WHEN json_valid(metadata) THEN
          CASE WHEN json_type(metadata, '$.delegation_run_id') = 'text'
            THEN NULLIF(trim(json_extract(metadata, '$.delegation_run_id')), '')
          END
        END
      )`;
const DELEGATION_CALL_NAME_EXPR = `(
        CASE WHEN json_valid(metadata) THEN
          CASE WHEN json_type(metadata, '$.delegation_call_name') = 'text'
            THEN NULLIF(trim(json_extract(metadata, '$.delegation_call_name')), '')
          END
        END
      )`;

/** Postgres の索引式 (baseline の索引と同じ式を使う)。 metadata が JSON で、 値が文字列のときだけ前後の空白を除いた値。 */
function postgresLinkExpr(d: SqlDialect, path: string): string {
  return `(CASE WHEN ${d.jsonIsString("metadata", path)} THEN NULLIF(trim(${d.jsonText("metadata", path)}), '') END)`;
}

/** metadata.delegation_run_id の索引式 (SQLite は migration 155 と字句まで同じ)。 */
export function delegationRunIdExpr(kind: DbKind): string {
  return kind === "sqlite" ? DELEGATION_RUN_ID_EXPR : postgresLinkExpr(dialectOf(kind), "$.delegation_run_id");
}

/** metadata.delegation_call_name の索引式 (SQLite は migration 155 と字句まで同じ)。 */
export function delegationCallNameExpr(kind: DbKind): string {
  return kind === "sqlite" ? DELEGATION_CALL_NAME_EXPR : postgresLinkExpr(dialectOf(kind), "$.delegation_call_name");
}

/** run-session-read-model.ts の LEGACY_LINK_WINDOW_MS と同じ窓。 */
const LEGACY_LINK_WINDOW_MS = 10 * 60 * 1000;

export interface DelegationRunLinkTarget {
  id: string;
  child_session_id: string | null;
  call_name: string;
  /** run の作成時刻 (ms)。 */
  created_at: number;
  /** 旧形式 (call_name + repo + 時刻) の結び付けを使う run か。 args に対象 repo がある run だけ true。 */
  usesLegacyLink: boolean;
}

export async function listDelegationSessionsForRuns(
  db: DbQueryable,
  runs: readonly DelegationRunLinkTarget[],
): Promise<SessionRow[]> {
  if (runs.length === 0) return [];
  const byId = new Map<string, SessionRow>();
  const add = (rows: SessionRow[]): void => {
    for (const row of rows) byId.set(row.id, row);
  };

  const childIds = runs.map((run) => run.child_session_id).filter((id): id is string => Boolean(id));
  if (childIds.length > 0) {
    add(await db.query<SessionRow>(`SELECT * FROM sessions WHERE id IN (${dialectOf(db).jsonEachText()})`,
      [JSON.stringify(childIds)]));
  }

  add(await db.query<SessionRow>(`SELECT * FROM sessions WHERE ${delegationRunIdExpr(db.kind)} IN (${dialectOf(db).jsonEachText()})`,
    [JSON.stringify(runs.map((run) => run.id))]));

  // call_name ごとに窓をまとめ、 run ごとの照会 (N+1) にしない。
  const windows = new Map<string, { from: number; to: number }>();
  for (const run of runs) {
    if (!run.usesLegacyLink) continue;
    const current = windows.get(run.call_name);
    const from = run.created_at - LEGACY_LINK_WINDOW_MS;
    const to = run.created_at + LEGACY_LINK_WINDOW_MS;
    windows.set(run.call_name, current
      ? { from: Math.min(current.from, from), to: Math.max(current.to, to) }
      : { from, to });
  }
  const legacySql = `SELECT * FROM sessions
      WHERE ${delegationCallNameExpr(db.kind)} = ?
        AND started_at BETWEEN ? AND ?
        AND ${delegationRunIdExpr(db.kind)} IS NULL`;
  for (const [callName, window] of windows) {
    // started_at は秒。 read model は started_at * 1000 を ms の窓と比べるので、 内側へ丸める。
    add(await db.query<SessionRow>(legacySql, [
      callName,
      Math.ceil(window.from / 1000),
      Math.floor(window.to / 1000),
    ]));
  }

  return [...byId.values()];
}
