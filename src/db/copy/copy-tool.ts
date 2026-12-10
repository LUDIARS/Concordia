/**
 * 写しの道具の入口 (spec/feature/db-copy.md)。 運用者が手で走らせる (`tools/db-copy.mjs`)。 Concordia のサービスも
 * コードもこれを呼ばない。
 *
 *   stores   写す保管庫の一覧 (名前・置き場の決まり・Postgres のスキーマ)
 *   scan     写す前の SQLite を読み、 表ごとの件数・ハッシュ・型と NUL の問題を数える (書かない)
 *   copy     SQLite → Postgres の作業用の DB へ写す (`--dry-run` は確かめて rollback)
 *   verify   SQLite と Postgres の件数・ハッシュ・採番を突き合わせる (書かない)
 *   reverse  Postgres → 新しい SQLite のファイルへ戻す (`--dry-run` は確かめてファイルを消す)
 *
 * - 保管庫 (`--store`)・置き場 (`--db` / `--out`)・接続先の DB の名前 (`--target-database` / `--source-database`) は必須。
 *   既定の置き場を黙って開かない。
 * - 接続 URL はコマンドラインに置かず、 env `CONCORDIA_COPY_DATABASE_URL` から読む。 DB の名前が引数と違えば断る。
 *   pg-test のテスト用のロールの URL と、 サービスの `CONCORDIA_DATABASE_URL` と同じ DB を指す URL も断る。
 * - 書く命令は `--service-stopped` (サービスを止めた宣言) か `--dry-run` が要る。
 * - 出すのは表名・列名・主キー・ハッシュ・件数・採番の値・問題の code だけ (移行の設計 §4.6)。 値と URL は出さない。
 *
 * SRP: 引数と接続先の守り、 開いて芯 (copy-engine) へ渡すことだけ。
 */

import { closeSync, existsSync, openSync, readSync, rmSync, statSync } from "node:fs";
import { dirname, resolve } from "node:path";

import { DB_URL_ENV, PostgresTarget } from "../db-target.js";
import type { DbPort } from "../port/types.js";
import { SIDE_STORES } from "../side-store/side-stores.js";
import { copyStore, DbCopyError, scanStore, verifyStore } from "./copy-engine.js";
import { buildCopyPlan, type CopyPlan } from "./copy-plan.js";
import {
  COPY_STORES,
  COPY_TRANSACTION_LIMITS,
  isCopyStoreName,
  openMigratedSqlite,
  openSqliteReadOnly,
  openSqliteWritable,
  postgresMigrationsOf,
  postgresSchemaOf,
  type CopyStoreName,
} from "./copy-stores.js";

export const COPY_URL_ENV = "CONCORDIA_COPY_DATABASE_URL";

/** pg-test のテスト用のロール (@ludiars/test-db の TEST_ACCOUNT)。 写しの道具はここへ向けない。 */
export const TEST_CLUSTER_ACCOUNT = "ludiars_test";

export class DbCopyToolError extends Error {
  constructor(message: string) {
    super(message);
    this.name = "DbCopyToolError";
  }
}

const USAGE = [
  "usage: node --import tsx tools/db-copy.mjs <stores|scan|copy|verify|reverse> [options]",
  "  stores                                                  list the stores to copy",
  "  scan    --store <name> --db <file>                      count, hash and check the SQLite rows (read only)",
  "  copy    --store <name> --db <file> --target-database <name> (--service-stopped | --dry-run)",
  "  verify  --store <name> --db <file> --target-database <name>",
  "  reverse --store <name> --out <new file> --source-database <name> (--service-stopped | --dry-run)",
  "  --json                                                  print JSON",
  `stores: ${COPY_STORES.join(", ")}`,
  `The Postgres URL is read from ${COPY_URL_ENV}; it is never taken from the command line.`,
].join("\n");

type Command = "stores" | "scan" | "copy" | "verify" | "reverse";
const COMMANDS = new Set<string>(["stores", "scan", "copy", "verify", "reverse"]);

export interface DbCopyOptions {
  readonly command: Command;
  readonly store: CopyStoreName | null;
  readonly db: string | null;
  readonly out: string | null;
  readonly database: string | null;
  readonly serviceStopped: boolean;
  readonly dryRun: boolean;
  readonly json: boolean;
}

export function parseDbCopyArgs(args: readonly string[]): DbCopyOptions {
  const [command, ...rest] = args;
  if (!command || !COMMANDS.has(command)) throw new DbCopyToolError(USAGE);
  const options = { command: command as Command, store: null as CopyStoreName | null, db: null as string | null, out: null as string | null, database: null as string | null, serviceStopped: false, dryRun: false, json: false };
  for (let index = 0; index < rest.length; index += 1) {
    const argument = rest[index]!;
    const value = (): string => {
      const next = rest[index + 1];
      if (next === undefined || next.startsWith("--")) throw new DbCopyToolError(`${argument} needs a value.\n${USAGE}`);
      index += 1;
      return next;
    };
    if (argument === "--store") {
      const name = value();
      if (!isCopyStoreName(name)) throw new DbCopyToolError(`Unknown store ${name}.\n${USAGE}`);
      options.store = name;
    } else if (argument === "--db") options.db = resolve(value());
    else if (argument === "--out") options.out = resolve(value());
    else if (argument === "--target-database" || argument === "--source-database") {
      const expected = command === "reverse" ? "--source-database" : "--target-database";
      if (argument !== expected) throw new DbCopyToolError(`${command} takes ${expected}, not ${argument}.\n${USAGE}`);
      options.database = value();
    } else if (argument === "--service-stopped") options.serviceStopped = true;
    else if (argument === "--dry-run") options.dryRun = true;
    else if (argument === "--json") options.json = true;
    else throw new DbCopyToolError(`Unknown option ${argument}.\n${USAGE}`);
  }
  validateOptions(options);
  return options;
}

function validateOptions(options: DbCopyOptions): void {
  const { command } = options;
  if (command === "stores") {
    if (options.store || options.db || options.out || options.database || options.dryRun || options.serviceStopped) {
      throw new DbCopyToolError("stores takes no options other than --json.");
    }
    return;
  }
  if (!options.store) throw new DbCopyToolError(`--store is required.\n${USAGE}`);
  if (command === "reverse") {
    if (!options.out) throw new DbCopyToolError(`reverse needs --out <new SQLite file>.\n${USAGE}`);
    if (options.db) throw new DbCopyToolError("reverse writes a new file with --out; it does not take --db.");
  } else {
    if (!options.db) throw new DbCopyToolError(`--db is required (the tool never opens a default database).\n${USAGE}`);
    if (options.out) throw new DbCopyToolError(`${command} does not take --out.`);
  }
  if (command !== "scan" && !options.database) {
    const flag = command === "reverse" ? "--source-database" : "--target-database";
    throw new DbCopyToolError(`${command} needs ${flag} <name>: the database named in ${COPY_URL_ENV}.\n${USAGE}`);
  }
  if (command === "scan" && options.database) throw new DbCopyToolError("scan reads the SQLite file only.");
  const writes = command === "copy" || command === "reverse";
  if (!writes && (options.dryRun || options.serviceStopped)) {
    throw new DbCopyToolError(`${command} does not write; it takes neither --dry-run nor --service-stopped.`);
  }
  if (writes && !options.dryRun && !options.serviceStopped) {
    throw new DbCopyToolError(`${command} writes: stop the Concordia services and pass --service-stopped, or pass --dry-run.`);
  }
  if (options.dryRun && options.serviceStopped) throw new DbCopyToolError("Pass either --dry-run or --service-stopped, not both.");
}

function parsePostgresUrl(value: string, name: string): URL {
  let parsed: URL;
  try {
    parsed = new URL(value);
  } catch {
    throw new DbCopyToolError(`${name} is not a valid URL.`);
  }
  if (parsed.protocol !== "postgres:" && parsed.protocol !== "postgresql:") throw new DbCopyToolError(`${name} must be a postgres:// URL.`);
  return parsed;
}

function databaseNameOf(url: URL): string {
  try {
    return decodeURIComponent(url.pathname.replace(/^\//, ""));
  } catch {
    return "";
  }
}

/** 同じ DB を指すか (ホスト・ポート・DB の名前。 ロールとパスワードは問わない)。 */
function sameDatabase(left: URL, right: URL): boolean {
  const port = (url: URL) => url.port || "5432";
  return left.hostname.toLowerCase() === right.hostname.toLowerCase() && port(left) === port(right) && databaseNameOf(left) === databaseNameOf(right);
}

/**
 * env の接続 URL を、 引数の DB の名前と突き合わせてから返す。 誤りの文に URL を出さない。
 * `refusedAccounts` は既定で pg-test のテスト用のロール (テストだけが空にする)。
 */
export function resolveCopyDatabase(
  env: NodeJS.ProcessEnv,
  expectedName: string,
  { refusedAccounts = [TEST_CLUSTER_ACCOUNT] }: { refusedAccounts?: readonly string[] } = {},
): PostgresTarget {
  const url = env[COPY_URL_ENV]?.trim();
  if (!url) throw new DbCopyToolError(`${COPY_URL_ENV} is not set. Put the work database's URL there (not on the command line).`);
  const parsed = parsePostgresUrl(url, COPY_URL_ENV);
  const name = databaseNameOf(parsed);
  if (name === "") throw new DbCopyToolError(`${COPY_URL_ENV} must name the work database.`);
  if (name !== expectedName) throw new DbCopyToolError(`${COPY_URL_ENV} names a different database than the one given on the command line.`);
  if (refusedAccounts.includes(decodeURIComponent(parsed.username))) {
    throw new DbCopyToolError(`${COPY_URL_ENV} uses the pg-test account; copies of real data go to a pg-local work database only.`);
  }
  const service = env[DB_URL_ENV]?.trim();
  if (service) {
    let serviceUrl: URL | null = null;
    try {
      serviceUrl = new URL(service);
    } catch {
      serviceUrl = null;
    }
    if (service === url || (serviceUrl && sameDatabase(serviceUrl, parsed))) {
      throw new DbCopyToolError(`${COPY_URL_ENV} points at the service's own database (${DB_URL_ENV}); copy into a separate work database.`);
    }
  }
  return new PostgresTarget(url);
}

function assertSqliteSource(path: string): void {
  if (!existsSync(path) || !statSync(path).isFile()) throw new DbCopyToolError("The --db file does not exist.");
  const fd = openSync(path, "r");
  try {
    const header = Buffer.alloc(15);
    if (readSync(fd, header, 0, header.length, 0) !== header.length || header.toString("latin1") !== "SQLite format 3") {
      throw new DbCopyToolError("The --db file is not a SQLite database.");
    }
  } finally {
    closeSync(fd);
  }
}

const SQLITE_COMPANIONS = ["", "-wal", "-shm", "-journal"];

function assertNewFile(path: string): void {
  if (SQLITE_COMPANIONS.some((suffix) => existsSync(`${path}${suffix}`))) {
    throw new DbCopyToolError("--out already exists; reverse writes a new file and never overwrites one.");
  }
  if (!existsSync(dirname(path))) throw new DbCopyToolError("The folder for --out does not exist.");
}

function removeSqliteFiles(path: string): void {
  for (const suffix of SQLITE_COMPANIONS) rmSync(`${path}${suffix}`, { force: true });
}

async function openPostgres(store: CopyStoreName, target: PostgresTarget, { readOnly }: { readOnly: boolean }): Promise<DbPort> {
  const { openPostgresPort } = await import("../postgres/open-postgres.js");
  const schema = postgresSchemaOf(store);
  const ledger = postgresMigrationsOf(store);
  return openPostgresPort(target, {
    ...(schema ? { schema } : {}),
    ...(readOnly ? { readOnly: true } : { migrations: ledger.migrations, expectedFingerprint: ledger.expectedFingerprint }),
    port: { limits: COPY_TRANSACTION_LIMITS },
  });
}

async function withPorts<T>(openers: ReadonlyArray<() => Promise<DbPort> | DbPort>, run: (...ports: DbPort[]) => Promise<T>): Promise<T> {
  const opened: DbPort[] = [];
  try {
    for (const open of openers) opened.push(await open());
    return await run(...opened);
  } finally {
    for (const port of opened.reverse()) await port.close().catch(() => undefined);
  }
}

/** 台帳を全部当てた in-memory の SQLite と、 そこから作った計画。 */
async function withPlan<T>(store: CopyStoreName, run: (plan: CopyPlan, canonical: DbPort) => Promise<T>): Promise<T> {
  const canonical = await openMigratedSqlite(store, ":memory:");
  try {
    return await run(buildCopyPlan(store, canonical), canonical);
  } finally {
    await canonical.close();
  }
}

/** 写す保管庫の一覧 (置き場の決まりだけ。 実のパスは出さない)。 */
export function storeList() {
  return {
    stores: [
      { name: "concordia", file: "concordia.db", location: "env CONCORDIA_DB_PATH", postgresSchema: "(default)", writers: ["concordia (and its workers)"] },
      ...SIDE_STORES.map((store) => ({
        name: store.name,
        file: store.file,
        location: store.location,
        postgresSchema: store.postgresSchema,
        writers: store.processes.filter((process) => process.access === "write").map((process) => process.code),
      })),
    ],
  };
}

async function runCommand(options: DbCopyOptions, postgres: PostgresTarget | null): Promise<Record<string, unknown>> {
  const store = options.store!;
  if (options.command === "scan") {
    assertSqliteSource(options.db!);
    return withPlan(store, (plan) => withPorts([() => openSqliteReadOnly(options.db!)], (source) => scanStore({ plan, source })));
  }
  if (options.command === "copy") {
    assertSqliteSource(options.db!);
    return withPlan(store, (plan, canonical) => withPorts(
      [() => openSqliteReadOnly(options.db!), () => openPostgres(store, postgres!, { readOnly: false })],
      (source, target) => copyStore({ plan, canonical, source: source!, target: target!, dryRun: options.dryRun }),
    ) as unknown as Promise<Record<string, unknown>>);
  }
  if (options.command === "verify") {
    assertSqliteSource(options.db!);
    return withPlan(store, (plan) => withPorts(
      [() => openSqliteReadOnly(options.db!), () => openPostgres(store, postgres!, { readOnly: true })],
      (source, target) => verifyStore({ plan, source: source!, target: target! }),
    ));
  }
  const out = options.out!;
  assertNewFile(out);
  let keep = false;
  try {
    // アプリと同じ台帳で作ってから写す (表・索引・台帳と migration が入れた行が揃う)。
    await (await openMigratedSqlite(store, out)).close();
    const result = await withPlan(store, (plan, canonical) => withPorts(
      [() => openPostgres(store, postgres!, { readOnly: true }), () => openSqliteWritable(out)],
      (source, target) => copyStore({ plan, canonical, source: source!, target: target!, dryRun: options.dryRun }),
    ));
    keep = result.committed;
    return result as unknown as Record<string, unknown>;
  } finally {
    // 試し実行と、 写せなかったときは、 作ったファイルを残さない。
    if (!keep) removeSqliteFiles(out);
  }
}

/** 結果が「うまくいった」か (終了コードに使う)。 */
export function dbCopySucceeded(command: Command, result: Record<string, unknown>): boolean {
  if (command === "stores") return true;
  const issues = result.issues as { total: number } | undefined;
  if (command === "scan") return issues?.total === 0;
  if (command === "verify") return issues?.total === 0 && (result.verification as { ok: boolean }).ok;
  return result.outcome === "copied" || result.outcome === "dry_run_rolled_back";
}

/** 道具の本体。 結果 (表名・主キー・ハッシュ・件数・code だけ) を返す。 */
export async function runDbCopyTool(
  args: readonly string[],
  { env = process.env, refusedAccounts }: { env?: NodeJS.ProcessEnv; refusedAccounts?: readonly string[] } = {},
): Promise<{ options: DbCopyOptions; result: Record<string, unknown>; ok: boolean }> {
  const options = parseDbCopyArgs(args);
  if (options.command === "stores") return { options, result: storeList(), ok: true };
  const postgres = options.command === "scan"
    ? null
    : resolveCopyDatabase(env, options.database!, refusedAccounts ? { refusedAccounts } : {});
  let result: Record<string, unknown>;
  try {
    result = await runCommand(options, postgres);
  } catch (error) {
    if (error instanceof DbCopyError) throw new DbCopyToolError(`${error.code}: ${error.message}`);
    throw error;
  }
  return { options, result: { command: options.command, ...result }, ok: dbCopySucceeded(options.command, result) };
}

function lines(value: unknown, prefix = ""): string[] {
  if (Array.isArray(value)) {
    if (value.length === 0) return [`${prefix.replace(/\.$/, "")}: (none)`];
    return value.flatMap((item, index) => lines(item, `${prefix}${index}.`));
  }
  if (value && typeof value === "object") {
    return Object.entries(value).flatMap(([key, item]) => (item && typeof item === "object"
      ? lines(item, `${prefix}${key}.`)
      : [`${prefix}${key}: ${String(item)}`]));
  }
  return [`${prefix.replace(/\.$/, "")}: ${String(value)}`];
}

/** 人が読む形 (1 行に 1 つの値)。 */
export function formatDbCopyResult(result: unknown): string {
  return lines(result).join("\n");
}
