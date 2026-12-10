/**
 * 写しの芯 (spec/feature/db-copy.md)。 写す元と写す先の口を受け、 どちらの向き (SQLite → Postgres、 Postgres → SQLite、
 * テストの SQLite → SQLite) も同じ手順で写す:
 *
 *   1. 写す元を 1 つのスナップショットで読み、 行ごとのハッシュと値の検査 (型・NUL・時刻の形) を取る。 SQLite の写す元は、
 *      表と列の形・台帳の版・外部キーの破れも確かめる。 問題が 1 件でもあれば、 写す先に何も書かずに止める。
 *   2. 写す先の 1 つの書き込みトランザクションで: 表と列の形を確かめ、 migration が作ったままの状態 (空、 または migration が
 *      入れた行だけ) であることを確かめ、 その行を消し、 写す元をもう一度読みながら入れ (1 と同じ行か確かめる)、 採番を合わせ、
 *      写した先を読み直して突き合わせる。 ずれがあれば rollback。 試し実行は全部通っても rollback する。
 *   3. Postgres の sequence は rollback で戻らないので、 写さなかったときは始める前の状態へ戻す。
 *
 * 結果に出すのは表名・列名・主キー・ハッシュ・件数・採番の値・問題の code だけ (移行の設計 §4.6)。
 *
 * SRP: 写す・確かめる手順だけ。 表の計画は copy-plan、 DB ごとの読み書きは copy-side の実装。
 */

import type { DbPort, DbQueryable } from "../port/types.js";
import { SQLITE_ONLY_TABLES, type CopyPlan, type CopyTable } from "./copy-plan.js";
import type { CopySide, TableShape } from "./copy-side.js";
import { POSTGRES_COPY_SIDE } from "./postgres-copy-side.js";
import { checkRow, IssueLog, type CopyIssue, type IssueSummary } from "./row-checks.js";
import { compareTableDigests, TableDigest, type DigestMismatch } from "./row-digest.js";
import { readSqliteLedger, SQLITE_COPY_SIDE, sqliteForeignKeyIssues } from "./sqlite-copy-side.js";

const MISMATCH_LIMIT = 100;

/** 写しを断った理由。 code で区別し、 文に値を含めない。 */
export class DbCopyError extends Error {
  constructor(readonly code: string, message: string) {
    super(message);
    this.name = "DbCopyError";
  }
}

class Rollback extends Error {
  constructor(readonly reason: string) {
    super(reason);
  }
}

export function sideFor(db: DbQueryable): CopySide {
  return db.kind === "postgres" ? POSTGRES_COPY_SIDE : SQLITE_COPY_SIDE;
}

interface ScanResult {
  readonly tables: Map<string, TableDigest>;
  readonly issues: IssueLog;
  readonly counters: Map<string, number | null>;
}

/** 表を主キーの順に頁ごとに読む。 */
async function* readTable(q: DbQueryable, side: CopySide, table: CopyTable) {
  let after: Record<string, unknown> | null = null;
  for (;;) {
    const page = await side.readPage(q, table, after);
    for (const entry of page) yield entry;
    if (page.length < table.pageSize) return;
    after = page[page.length - 1]!.row;
  }
}

/** 開いた DB の表と列を計画と比べる。 */
export function shapeIssues(shape: TableShape, plan: CopyPlan, kind: "sqlite" | "postgres", label: "source" | "target"): CopyIssue[] {
  const issues: CopyIssue[] = [];
  const prefix = label === "target" ? "target_" : "";
  for (const table of plan.tables) {
    const present = shape.get(table.name);
    if (!present) {
      issues.push({ table: table.name, column: null, primaryKey: null, code: `${prefix}missing_table` });
      continue;
    }
    const expected = table.columns
      .map((column) => column.name)
      .filter((name) => !(kind === "sqlite" && table.copiesRowid && name === "rowid"));
    const allowed = new Set([...expected, ...(kind === "postgres" ? table.postgresOnlyColumns : [])]);
    for (const name of expected.filter((column) => !present.includes(column))) {
      issues.push({ table: table.name, column: name, primaryKey: null, code: `${prefix}missing_column` });
    }
    for (const name of present.filter((column) => !allowed.has(column))) {
      issues.push({ table: table.name, column: name, primaryKey: null, code: `${prefix}unexpected_column` });
    }
  }
  if (label === "source") {
    const known = new Set([...plan.tables.map((table) => table.name), "schema_migrations", ...SQLITE_ONLY_TABLES]);
    for (const name of shape.keys()) {
      if (!known.has(name)) issues.push({ table: name, column: null, primaryKey: null, code: "unexpected_table" });
    }
  }
  return issues;
}

function ledgerIssues(ledger: ReadonlyMap<number, string>, plan: CopyPlan): CopyIssue[] {
  const issues: CopyIssue[] = [];
  const issue = (version: number, code: string): CopyIssue => ({ table: "schema_migrations", column: "version", primaryKey: String(version), code });
  for (const [version, checksum] of plan.ledger) {
    const applied = ledger.get(version);
    if (applied === undefined) issues.push(issue(version, "sqlite_migration_pending"));
    else if (applied !== checksum) issues.push(issue(version, "migration_checksum_mismatch"));
  }
  for (const version of ledger.keys()) {
    if (!plan.ledger.has(version)) issues.push(issue(version, "unknown_migration"));
  }
  return issues;
}

/**
 * 1 つの DB を読み、 表ごとのハッシュ・問題・採番を返す。 書かない。 `checks` は写す元として値を確かめるか
 * (写した先を読み直すときは、 写した値そのものを比べるので外す)。
 */
export async function scanState(q: DbQueryable, side: CopySide, plan: CopyPlan, { checks = true }: { checks?: boolean } = {}): Promise<ScanResult> {
  const issues = new IssueLog();
  const tables = new Map<string, TableDigest>();
  const counters = new Map<string, number | null>();
  if (checks && side.kind === "sqlite") {
    const shape = shapeIssues(await side.describe(q), plan, "sqlite", "source");
    issues.add(shape);
    if (shape.length > 0) return { tables, issues, counters };
    issues.add(ledgerIssues(await readSqliteLedger(q), plan));
    issues.add(await sqliteForeignKeyIssues(q, plan.tables));
  }
  for (const table of plan.tables) {
    const digest = new TableDigest(table);
    let top = 0;
    for await (const { row, facts } of readTable(q, side, table)) {
      if (checks) issues.add(checkRow(table, row, facts));
      digest.add(row);
      const id = table.identity ? row[table.identity.column] : null;
      if (typeof id === "number" && Number.isSafeInteger(id)) top = Math.max(top, id);
    }
    tables.set(table.name, digest);
    const counter = await side.readCounter(q, table);
    counters.set(table.name, counter);
    if (!checks) continue;
    const nullKeys = await side.nullPrimaryKeys(q, table);
    issues.add(Array.from({ length: nullKeys }, () => ({ table: table.name, column: table.primaryKey.join("/"), primaryKey: null, code: "not_null" })));
    if (await side.countRows(q, table) !== digest.rows + nullKeys) {
      issues.add([{ table: table.name, column: null, primaryKey: null, code: "unread_rows" }]);
    }
    issues.add(await side.selfReferenceIssues(q, table));
    if (counter !== null && (!Number.isSafeInteger(counter) || counter <= top)) {
      issues.add([{ table: table.name, column: table.identity!.column, primaryKey: null, code: "counter_behind" }]);
    }
  }
  return { tables, issues, counters };
}

export interface TableReport {
  readonly sourceRows: number;
  readonly targetRows: number | null;
  readonly sourceDigest: string;
  readonly targetDigest: string | null;
  readonly match: boolean;
}

export interface CounterReport {
  readonly source: number | null;
  readonly target: number | null;
  /** 写す先が SQLite で AUTOINCREMENT でない表は、 SQLite が最大 + 1 から振るので一致を求めない。 */
  readonly strict: boolean;
  readonly match: boolean;
}

export interface Verification {
  readonly ok: boolean;
  readonly tables: Record<string, TableReport>;
  readonly counters: Record<string, CounterReport>;
  readonly mismatches: DigestMismatch[];
  readonly mismatchTotal: number;
}

/** 写す元と写す先の読み取りの突き合わせ。 */
export function compareScans(plan: CopyPlan, source: ScanResult, target: Pick<ScanResult, "tables" | "counters">, targetKind: "sqlite" | "postgres"): Verification {
  const mismatches: DigestMismatch[] = [];
  const tables: Record<string, TableReport> = {};
  const counters: Record<string, CounterReport> = {};
  for (const table of plan.tables) {
    const sourceDigest = source.tables.get(table.name)!;
    const targetDigest = target.tables.get(table.name);
    const sourceHash = sourceDigest.digest();
    const targetHash = targetDigest?.digest() ?? null;
    tables[table.name] = {
      sourceRows: sourceDigest.rows,
      targetRows: targetDigest?.rows ?? null,
      sourceDigest: sourceHash,
      targetDigest: targetHash,
      match: targetDigest !== undefined && sourceHash === targetHash && sourceDigest.rows === targetDigest.rows,
    };
    if (targetDigest) mismatches.push(...compareTableDigests(sourceDigest, targetDigest));
    if (table.identity) {
      const strict = !(targetKind === "sqlite" && !table.identity.autoincrement);
      const sourceCounter = source.counters.get(table.name) ?? null;
      const targetCounter = target.counters.get(table.name) ?? null;
      counters[table.name] = {
        source: sourceCounter,
        target: targetCounter,
        strict,
        match: strict ? sourceCounter === targetCounter : targetCounter !== null,
      };
    }
  }
  const ok = Object.values(tables).every((table) => table.match)
    && mismatches.length === 0
    && Object.values(counters).every((counter) => counter.match);
  return { ok, tables, counters, mismatches: mismatches.slice(0, MISMATCH_LIMIT), mismatchTotal: mismatches.length };
}

function tableSummary(scan: ScanResult): Record<string, { rows: number; digest: string }> {
  return Object.fromEntries([...scan.tables].map(([name, digest]) => [name, { rows: digest.rows, digest: digest.digest() }]));
}

function readSnapshot<T>(db: DbPort, run: (q: DbQueryable) => Promise<T>): Promise<T> {
  return db.transaction(run, { mode: "read" });
}

/** migration が作ったままの状態 (台帳を当てた空の SQLite と同じ行) の表ごとのハッシュ。 */
export async function freshState(canonical: DbPort, plan: CopyPlan): Promise<Map<string, TableDigest>> {
  return (await readSnapshot(canonical, (q) => scanState(q, SQLITE_COPY_SIDE, plan, { checks: false }))).tables;
}

async function assertFreshTarget(q: DbQueryable, side: CopySide, plan: CopyPlan, fresh: Map<string, TableDigest>): Promise<void> {
  const shape = shapeIssues(await side.describe(q), plan, side.kind, "target");
  if (shape.length > 0) {
    throw new DbCopyError("target_shape", `The copy target's tables do not match this build (${shape.length} differences, first: ${shape[0]!.code} ${shape[0]!.table}).`);
  }
  const occupied: string[] = [];
  for (const table of plan.tables) {
    const digest = new TableDigest(table);
    for await (const { row } of readTable(q, side, table)) digest.add(row);
    const expected = fresh.get(table.name)!;
    if (digest.rows !== expected.rows || digest.digest() !== expected.digest()) occupied.push(table.name);
  }
  if (occupied.length > 0) {
    throw new DbCopyError("target_not_empty", `The copy target already has rows in: ${occupied.slice(0, 20).join(", ")}. Copy only into a newly created work database.`);
  }
}

/**
 * 写す元を読みながら写す先へ入れる (外部キーの親が先)。 写した行のハッシュを返す。 写す元はトランザクションの外で頁ごとに
 * 読む (サービスを止めて走らせる。 1 回目のスナップショットと同じ行かはハッシュで確かめる)。 SQLite のトランザクションは
 * DB 以外を待てないので、 写す元を写す先のトランザクションの中に重ねない。
 */
async function copyRows(
  source: DbQueryable,
  sourceSide: CopySide,
  plan: CopyPlan,
  insert: (table: CopyTable, rows: Record<string, unknown>[]) => Promise<void>,
): Promise<Map<string, TableDigest>> {
  const copied = new Map<string, TableDigest>();
  for (const table of plan.tables) {
    const digest = new TableDigest(table);
    let batch: Record<string, unknown>[] = [];
    for await (const { row } of readTable(source, sourceSide, table)) {
      digest.add(row);
      batch.push(row);
      if (batch.length >= table.pageSize) {
        await insert(table, batch);
        batch = [];
      }
    }
    if (batch.length > 0) await insert(table, batch);
    copied.set(table.name, digest);
  }
  return copied;
}

export type CopyOutcome = "copied" | "dry_run_rolled_back" | "refused_source_issues" | "source_changed" | "verification_failed";

export interface CopyResult {
  readonly store: string;
  readonly direction: string;
  readonly dryRun: boolean;
  committed: boolean;
  /**
   * 写す先に書きかけが残ったので、 呼ぶ側が写す先を捨てる (SQLite の写す先だけ。 新しいファイルへ写すので、 そのファイルを消す)。
   * Postgres の写す先は 1 つのトランザクションで rollback するので false。
   */
  discardTarget: boolean;
  outcome: CopyOutcome | null;
  readonly source: { tables: Record<string, { rows: number; digest: string }> };
  readonly issues: IssueSummary;
  verification: Verification | null;
}

interface CopyArgs {
  readonly plan: CopyPlan;
  readonly canonical: DbPort;
  readonly source: DbPort;
  readonly target: DbPort;
  readonly dryRun?: boolean;
}

async function prepareTarget(q: DbQueryable, side: CopySide, plan: CopyPlan, fresh: Map<string, TableDigest>): Promise<void> {
  await assertFreshTarget(q, side, plan, fresh);
  for (const table of [...plan.tables].reverse()) {
    if (fresh.get(table.name)!.rows > 0) await side.deleteRows(q, table);
  }
}

async function writeCounters(q: DbQueryable, side: CopySide, plan: CopyPlan, scan: ScanResult): Promise<void> {
  for (const table of plan.tables) {
    const next = scan.counters.get(table.name);
    if (table.identity && next !== null && next !== undefined) await side.writeCounter(q, table, next);
  }
}

/** Postgres の写す先: 1 つの書き込みトランザクションで写し、 確かめ、 試し実行・ずれは rollback する。 */
async function copyAtomically({ plan, source, target, dryRun }: CopyArgs, scan: ScanResult, fresh: Map<string, TableDigest>, result: CopyResult): Promise<void> {
  const sourceSide = sideFor(source);
  const targetSide = sideFor(target);
  const sequenceStates = targetSide.readSequenceStates
    ? await readSnapshot(target, (q) => targetSide.readSequenceStates!(q, plan.tables))
    : null;
  try {
    await target.transaction(async (q) => {
      await prepareTarget(q, targetSide, plan, fresh);
      const copied = await copyRows(source, sourceSide, plan, (table, rows) => targetSide.insertRows(q, table, rows));
      const drift = compareScans(plan, scan, { tables: copied, counters: scan.counters }, "postgres");
      if (!drift.ok) {
        result.verification = drift;
        throw new Rollback("source_changed");
      }
      await writeCounters(q, targetSide, plan, scan);
      const targetScan = await scanState(q, targetSide, plan, { checks: false });
      result.verification = compareScans(plan, scan, targetScan, target.kind);
      if (!result.verification.ok) throw new Rollback("verification_failed");
      if (dryRun) throw new Rollback("dry_run");
    }, { mode: "write" });
    result.committed = true;
    result.outcome = "copied";
  } catch (error) {
    if (!(error instanceof Rollback)) throw error;
    result.outcome = error.reason === "dry_run" ? "dry_run_rolled_back" : (error.reason as CopyOutcome);
  } finally {
    // setval は rollback で戻らないので、 写さなかったときは前の状態へ戻す。
    if (!result.committed && sequenceStates !== null) {
      await target.transaction((q) => targetSide.restoreSequenceStates!(q, sequenceStates), { mode: "write" });
    }
  }
}

/**
 * SQLite の写す先 (新しいファイル): 頁ごとの短いトランザクションで入れる (SQLite のトランザクションは Postgres の読み取りを
 * 待てない)。 写せなかったとき・試し実行は、 呼ぶ側が写す先のファイルを消す (`discardTarget`)。
 */
async function copyIncrementally({ plan, source, target, dryRun }: CopyArgs, scan: ScanResult, fresh: Map<string, TableDigest>, result: CopyResult): Promise<void> {
  const sourceSide = sideFor(source);
  const targetSide = sideFor(target);
  result.discardTarget = true;
  await target.transaction((q) => prepareTarget(q, targetSide, plan, fresh), { mode: "write" });
  const copied = await copyRows(source, sourceSide, plan, (table, rows) =>
    target.transaction((q) => targetSide.insertRows(q, table, rows), { mode: "write" }));
  const drift = compareScans(plan, scan, { tables: copied, counters: scan.counters }, "postgres");
  if (!drift.ok) {
    result.verification = drift;
    result.outcome = "source_changed";
    return;
  }
  await target.transaction((q) => writeCounters(q, targetSide, plan, scan), { mode: "write" });
  const targetScan = await readSnapshot(target, (q) => scanState(q, targetSide, plan, { checks: false }));
  result.verification = compareScans(plan, scan, targetScan, target.kind);
  if (!result.verification.ok) {
    result.outcome = "verification_failed";
    return;
  }
  if (dryRun) {
    result.outcome = "dry_run_rolled_back";
    return;
  }
  result.committed = true;
  result.discardTarget = false;
  result.outcome = "copied";
}

/**
 * 写す。 `source` と `target` は口。 `canonical` は台帳を全部当てた SQLite (migration が作ったままの状態を知るため)。
 * `dryRun` は全部を確かめてから取り消す (Postgres は rollback、 SQLite は `discardTarget` で呼ぶ側が消す)。
 */
export async function copyStore(args: CopyArgs): Promise<CopyResult> {
  const { plan, canonical, source, target, dryRun = false } = args;
  const scan = await readSnapshot(source, (q) => scanState(q, sideFor(source), plan));
  const result: CopyResult = {
    store: plan.store,
    direction: `${source.kind}-to-${target.kind}`,
    dryRun,
    committed: false,
    discardTarget: false,
    outcome: null,
    source: { tables: tableSummary(scan) },
    issues: scan.issues.toJSON(),
    verification: null,
  };
  if (scan.issues.total > 0) {
    result.outcome = "refused_source_issues";
    return result;
  }
  const fresh = await freshState(canonical, plan);
  if (target.kind === "postgres") await copyAtomically(args, scan, fresh, result);
  else await copyIncrementally(args, scan, fresh, result);
  return result;
}

/** 写した後の確かめ。 どちらにも書かない。 */
export async function verifyStore({ plan, source, target }: { plan: CopyPlan; source: DbPort; target: DbPort }) {
  const scan = await readSnapshot(source, (q) => scanState(q, sideFor(source), plan));
  const targetScan = await readSnapshot(target, (q) => scanState(q, sideFor(target), plan, { checks: false }));
  return {
    store: plan.store,
    direction: `${source.kind}-to-${target.kind}`,
    source: { tables: tableSummary(scan) },
    issues: scan.issues.toJSON(),
    verification: compareScans(plan, scan, targetScan, target.kind),
  };
}

/** 写す元だけを読む (写す前の件数・ハッシュ・問題)。 */
export async function scanStore({ plan, source }: { plan: CopyPlan; source: DbPort }) {
  const scan = await readSnapshot(source, (q) => scanState(q, sideFor(source), plan));
  return {
    store: plan.store,
    kind: source.kind,
    tables: tableSummary(scan),
    counters: Object.fromEntries(scan.counters),
    issues: scan.issues.toJSON(),
  };
}
