// P7k の突き合わせの期待値を TS 版で書き出す (計画の決定 47)。
//   node --experimental-transform-types --no-warnings native/parity/tools/retention.mjs > native/parity/fixtures/retention.json
// パッケージは入れない。ts-loader.mjs・zod-lite.mjs と hono の代わりはそのまま使い、DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: 保存期間の解決 (src/retention/policy.ts)、掃除の判定 (sweep-schedule.ts)、掃除の繰り返し
// (retention-sweep.ts を消去の実行記録の手順だけで)、成功の時刻 (db/retention-state-repo.ts)、消去の実行記録の期限
// (db/retention-expiry-repo.ts の deleteErasureLog)、空き領域と WAL の判定 (db/nightly-vacuum.ts・wal-guard.ts の純関数)、
// 人ごとの書き出しと削除 (db/personal-data-repo.ts) のうち C++ 版が書く表 (staff_members と privacy_erasure_log) の分、
// /v1/privacy の口 (api/privacy.ts。管理トークンの確認は C++ 版の既存の確認 (決定 23) なので、ここでは素通しにする)。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
Date.now = () => NOW_MS;

const schema = await load("db/schema.ts");
const policy = await load("retention/policy.ts");
const schedule = await load("retention/sweep-schedule.ts");
const { runRetentionSweep } = await load("retention/retention-sweep.ts");
const { RetentionStateRepo } = await load("db/retention-state-repo.ts");
const { RetentionExpiryRepo } = await load("db/retention-expiry-repo.ts");
const { assessWalHealth } = await load("db/wal-guard.ts");
const { VACUUM_RECOMMEND_FREE_RATIO } = await load("db/nightly-vacuum.ts");
const { PersonalDataRepo, isPersonId } = await load("db/personal-data-repo.ts");
const { notCoveredStores } = await load("retention/not-covered.ts");
const { privacyRouter } = await load("api/privacy.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));

function betterSqlite(raw) {
  return {
    prepare: (sql) => {
      const stmt = raw.prepare(sql);
      return { all: (...p) => stmt.all(...p), get: (...p) => stmt.get(...p), run: (...p) => stmt.run(...p) };
    },
    exec: (sql) => raw.exec(sql),
    pragma: (text) => raw.exec(`PRAGMA ${text}`),
    transaction: (fn) => {
      const run = (begin) => (...args) => {
        raw.exec(begin);
        try { const r = fn(...args); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
      };
      const tx = run("BEGIN");
      tx.immediate = run("BEGIN IMMEDIATE");
      tx.deferred = run("BEGIN DEFERRED");
      tx.exclusive = run("BEGIN EXCLUSIVE");
      return tx;
    },
  };
}
function dbPort(raw) {
  const port = {
    kind: "sqlite",
    query: async (sql, params = []) => raw.prepare(sql).all(...params).map((row) => ({ ...row })),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  };
  port.transaction = async (fn) => {
    raw.exec("BEGIN IMMEDIATE");
    try { const r = await fn(port); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
  };
  return port;
}
function freshDb() {
  const raw = new DatabaseSync(":memory:");
  schema.applyMigrations(betterSqlite(raw));
  return raw;
}
const tableShape = (raw, name) => ({
  sql: raw.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?").get(name)?.sql ?? null,
  indexes: raw.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name").all(name).map((r) => ({ ...r })),
  columns: raw.prepare("SELECT cid, name, type, \"notnull\", dflt_value, pk FROM pragma_table_info(?)").all(name).map((r) => ({ ...r })),
});

// ---- 表の形 ----
{
  const raw = freshDb();
  out.schema = { privacy_erasure_log: tableShape(raw, "privacy_erasure_log"), schema_meta: tableShape(raw, "schema_meta"), staff_members: tableShape(raw, "staff_members") };
}

// ---- 保存期間の解決 ----
out.policy = { default: plain(policy.DEFAULT_RETENTION_POLICY), env: plain(policy.RETENTION_ENV), cases: [] };
for (const env of [
  {},
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "200" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: " 45 " },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "   " },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "0" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "-3" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "1.5" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "1e3" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "abc" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "007" },
  { CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "20" },
  { CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS: "10", CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "10" },
  { CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS: "200" },
  { CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS: "200", CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS: "200" },
  { CONCORDIA_LOG_ARCHIVE_RETENTION_DAYS: "1", CONCORDIA_CHANNEL_ARCHIVE_RETENTION_DAYS: "2", CONCORDIA_DELIVERED_INPUT_BODY_RETENTION_DAYS: "9",
    CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS: "400" },
  { CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS: "x1" },
]) {
  try {
    out.policy.cases.push({ env, policy: plain(policy.resolveRetentionPolicy(env)) });
  } catch (error) {
    out.policy.cases.push({ env, error: errorOf(error) });
  }
}
out.cutoff = [[NOW_MS, 180], [NOW_MS, 1], [0, 30]].map(([now, days]) => ({ now, days, cutoff: policy.retentionCutoffMs(now, days) }));

// ---- 掃除の判定 ----
const H = 60 * 60 * 1000;
out.schedule = [];
for (const input of [
  { nowMs: NOW_MS, inNightWindow: false, lastSuccessMs: null, lastAttemptMs: null },
  { nowMs: NOW_MS, inNightWindow: true, lastSuccessMs: null, lastAttemptMs: null },
  { nowMs: NOW_MS, inNightWindow: true, lastSuccessMs: NOW_MS - 2 * H, lastAttemptMs: null },
  { nowMs: NOW_MS, inNightWindow: true, lastSuccessMs: NOW_MS - 3 * H, lastAttemptMs: null },
  { nowMs: NOW_MS, inNightWindow: false, lastSuccessMs: NOW_MS - 24 * H, lastAttemptMs: null },
  { nowMs: NOW_MS, inNightWindow: false, lastSuccessMs: NOW_MS - 24 * H - 1, lastAttemptMs: null },
  { nowMs: NOW_MS, inNightWindow: false, lastSuccessMs: null, lastAttemptMs: NOW_MS - 30 * 60 * 1000 },
  { nowMs: NOW_MS, inNightWindow: false, lastSuccessMs: null, lastAttemptMs: NOW_MS - H },
  { nowMs: NOW_MS, inNightWindow: true, lastSuccessMs: NOW_MS - 30 * H, lastAttemptMs: NOW_MS - 10 * 60 * 1000 },
  { nowMs: NOW_MS, inNightWindow: true, lastSuccessMs: NOW_MS - 5 * H, lastAttemptMs: NOW_MS - 5 * H },
  { nowMs: NOW_MS, inNightWindow: true, lastSuccessMs: NOW_MS - 5 * H, lastAttemptMs: NOW_MS - 6 * H },
]) out.schedule.push({ input, run: schedule.shouldRunRetentionSweep(input) });
out.schedule_constants = { window: schedule.RETENTION_WINDOW_MS, catchUp: schedule.RETENTION_CATCH_UP_AFTER_MS, retry: schedule.RETENTION_RETRY_AFTER_MS };

// ---- 成功の時刻 ----
{
  const raw = freshDb();
  raw.prepare("DELETE FROM schema_meta WHERE key = 'retention.last_success_at'").run();
  const state = new RetentionStateRepo(dbPort(raw));
  const steps = [];
  steps.push({ op: "empty", value: await state.lastSuccessMs() });
  await state.recordSuccess(NOW_MS + 0.7);
  steps.push({ op: "record", value: await state.lastSuccessMs() });
  await state.recordSuccess(NOW_MS + 5000);
  steps.push({ op: "record-again", value: await state.lastSuccessMs() });
  raw.prepare("UPDATE schema_meta SET value = 'abc' WHERE key = 'retention.last_success_at'").run();
  steps.push({ op: "broken", value: await state.lastSuccessMs() });
  out.state = { steps, row: raw.prepare("SELECT key, value FROM schema_meta WHERE key = 'retention.last_success_at'").all().map((r) => ({ ...r })) };
}

// ---- 消去の実行記録の期限 (時計をずらした写し) ----
{
  out.erasure_log = [];
  const DAY = 24 * H;
  for (const scenario of [
    { name: "default", days: 180, chunk: 500, maxRows: 20000, ages: [0, 179, 180, 181, 400, 181, 1000] },
    { name: "chunked", days: 10, chunk: 2, maxRows: 20000, ages: [11, 12, 13, 14, 15, 1, 2] },
    { name: "truncated", days: 10, chunk: 2, maxRows: 3, ages: [11, 12, 13, 14, 15, 16, 2] },
    { name: "none", days: 10, chunk: 500, maxRows: 20000, ages: [1, 2, 3] },
  ]) {
    const raw = freshDb();
    for (const [index, age] of scenario.ages.entries()) {
      raw.prepare("INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES (?, ?, ?, ?)")
        .run(index % 2 ? "message_delete" : "person_erase", "discord", "{}", NOW_MS - age * DAY - (age === 180 ? -1 : 0));
    }
    const expiry = new RetentionExpiryRepo(dbPort(raw));
    const calls = [];
    const result = await runRetentionSweep({
      policy: { ...policy.DEFAULT_RETENTION_POLICY, personalMetadataDays: scenario.days },
      nowMs: () => NOW_MS,
      pruneArchiveFiles: async () => ({ deleted: 0, failed: 0 }),
      fileSteps: [],
      dbSteps: [{ name: "erasure-log", days: (p) => p.personalMetadataDays, run: async (cutoff, limit) => { const n = await expiry.deleteErasureLog(cutoff, limit); calls.push([cutoff, limit, n]); return n; } }],
      chunkSize: scenario.chunk, maxRowsPerStep: scenario.maxRows, yieldToLoop: async () => undefined,
    });
    out.erasure_log.push({ ...scenario, seed: raw.prepare("SELECT 1").all().length && scenario.ages, calls, result: plain(result),
      remaining: raw.prepare("SELECT id, kind, created_at FROM privacy_erasure_log ORDER BY id").all().map((r) => ({ ...r })) });
  }
}

// ---- 空き領域と WAL の判定 ----
out.vacuum_threshold = VACUUM_RECOMMEND_FREE_RATIO;
out.wal_health = [
  [{ busy: 0, log: 0, checkpointed: 0 }, 0],
  [{ busy: 0, log: 10, checkpointed: 10 }, 100],
  [{ busy: 1, log: 10, checkpointed: 10 }, 100],
  [{ busy: 0, log: 10, checkpointed: 4 }, 100],
  [{ busy: 0, log: 4, checkpointed: 10 }, 100],
  [{ busy: 0, log: 0, checkpointed: 0 }, 64 * 1024 * 1024],
  [{ busy: 0, log: 0, checkpointed: 0 }, 64 * 1024 * 1024 + 1],
].map(([result, bytes]) => ({ result, bytes, health: assessWalHealth(result, bytes) }));

// ---- 人ごとの書き出しと削除 (名簿と実行記録) ----
out.person_ids = [["discord", "123456789012345678"], ["discord", "abc-def"], ["slack", "U012ABCDEF"], ["slack", ""], ["github", "octo-cat"],
  ["github", "octo_cat"], ["github", "a".repeat(39)], ["github", "a".repeat(40)], ["discord", "a".repeat(64)], ["discord", "a".repeat(65)], ["discord", "x%"]]
  .map(([platform, id]) => ({ platform, id, valid: isPersonId(platform, id) }));
const seedStaff = (raw) => {
  for (const [platform, id, role, note] of [["discord", "111111111111111111", "manager", "メモ"], ["discord", "222222222222222222", "staff", ""],
    ["slack", "U111", "executive", "slack の人"], ["slack", "111111111111111111", "staff", "同じ ID の別の platform"]]) {
    raw.prepare(`INSERT INTO staff_members (platform, platform_user_id, display_name, profile_name, role, note, first_seen_at, last_seen_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`).run(platform, id, `name-${id}`, `profile-${id}`, role, note, 100, 200, 300);
  }
};
{
  out.person = [];
  for (const [platform, id] of [["discord", "111111111111111111"], ["slack", "U111"], ["slack", "999"], ["github", "octo"]]) {
    const raw = freshDb();
    seedStaff(raw);
    const repo = new PersonalDataRepo(dbPort(raw));
    const exported = await repo.exportPerson(platform, id, NOW_MS);
    const report = await repo.erasePersonWithReport(platform, id, NOW_MS + 7);
    const again = await repo.erasePersonWithReport(platform, id, NOW_MS + 9);
    out.person.push({
      platform, id, exported_at: exported.exported_at, staff_members: plain(exported.stores.staff_members ?? []), stores: Object.keys(exported.stores),
      incomplete: exported.incomplete, erased: report.counts.staff_members ?? 0, erased_again: again.counts.staff_members ?? 0,
      log: raw.prepare("SELECT kind, platform, created_at FROM privacy_erasure_log ORDER BY id").all().map((r) => ({ ...r })),
      log_counts: raw.prepare("SELECT counts_json FROM privacy_erasure_log ORDER BY id").all().map((r) => JSON.parse(r.counts_json)),
      staff_left: raw.prepare("SELECT platform, platform_user_id FROM staff_members ORDER BY platform, platform_user_id").all().map((r) => ({ ...r })),
    });
  }
}

// ---- /v1/privacy の口 ----
function match(pattern, path) {
  const a = pattern.split("/").filter(Boolean);
  const b = path.split("/").filter(Boolean);
  if (a.length !== b.length) return null;
  const params = {};
  for (let i = 0; i < a.length; i++) {
    if (a[i].startsWith(":")) params[a[i].slice(1)] = decodeURIComponent(b[i]);
    else if (a[i] !== b[i]) return null;
  }
  return params;
}
async function call(app, request) {
  const url = new URL(request.target, "http://localhost:4100");
  const path = url.pathname.replace(/\/+$/, "") || "/";
  const route = app.routes.find((r) => r.method === request.method && match(r.path, path));
  if (!route) return { status: 404, body: null };
  const c = {
    req: { method: request.method, url: url.href, query: () => undefined, param: (k) => match(route.path, path)[k], header: () => undefined,
      json: async () => JSON.parse(request.body ?? "") },
    header: () => undefined,
    json: (body, status = 200) => ({ status, body }),
  };
  return route.handler(c);
}
{
  const raw = freshDb();
  seedStaff(raw);
  const repo = new PersonalDataRepo(dbPort(raw));
  const days = { ...policy.DEFAULT_RETENTION_POLICY };
  out.not_covered = plain(notCoveredStores(days, 7));
  const app = privacyRouter({ repo, authorize: async (_c, next) => next(), notCovered: () => notCoveredStores(days, 7), policyViolationBlockDays: () => 365 });
  out.routes = [];
  for (const [method, target, body] of [
    ["GET", "/people/line/111111111111111111"],
    ["GET", "/people/discord/x%25y"],
    ["GET", "/people/github/octo_cat"],
    ["GET", "/people/cernere/not-a-cernere-id!"],
    ["GET", "/people/discord/111111111111111111"],
    ["DELETE", "/people/discord/111111111111111111", "not json"],
    ["DELETE", "/people/discord/111111111111111111", JSON.stringify({})],
    ["DELETE", "/people/discord/111111111111111111", JSON.stringify({ confirm: "" })],
    ["DELETE", "/people/discord/111111111111111111", JSON.stringify({ confirm: "222222222222222222" })],
    ["DELETE", "/people/discord/111111111111111111", JSON.stringify({ confirm: "x".repeat(65) })],
    ["DELETE", "/people/line/1", JSON.stringify({ confirm: "1" })],
    ["DELETE", "/people/discord/111111111111111111", JSON.stringify({ confirm: "111111111111111111", extra: 1 })],
    ["DELETE", "/people/discord/111111111111111111", JSON.stringify({ confirm: "111111111111111111" })],
  ]) {
    const response = await call(app, { method, target, body });
    const b = plain(response.body);
    const summary = b && b.stores ? { platform: b.platform, platform_user_id: b.platform_user_id, staff_members: b.stores.staff_members }
      : b && b.counts ? { ok: b.ok, staff_members: b.counts.staff_members, retained: b.retained } : b;
    out.routes.push({ method, target, body: body ?? null, status: response.status, response: summary });
  }
}

process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
