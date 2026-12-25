// P7h の突き合わせの期待値を TS 版で書き出す (計画の決定 44)。
//   node --experimental-transform-types --no-warnings native/parity/tools/desk.mjs > native/parity/fixtures/desk.json
// パッケージは入れない。hono・zod などは ts-loader.mjs の代わりで通し、DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: 依頼窓口の純関数 (desk-request-policy.ts・routing-policy.ts・desk-notices.ts)・desk_requests の形・
// 受付と人の操作の use case (DeskService)・/v1/desk の口・管制カードの人の捌き (ControlCardsService と PATCH /v1/control/cards/:id)・
// 依頼のカードの元 (sources.ts の deskIssues)。
// zod-lite は文言を作れないので、zod の検査で断る応答の detail は空の配列になる (状態と error だけを比べ、文言は C++ 版のテストで見る)。
// 依頼の id は作った順に req-1, req-2 … (C++ 版のテストも同じ順に同じ id を渡す)。時刻は ports の now で決める。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const schema = await load("db/schema.ts");
const policy = await load("desk/desk-request-policy.ts");
const routing = await load("desk/routing-policy.ts");
const notices = await load("discord/desk-notices.ts");
const { DeskRepository } = await load("desk/repository.ts");
const { DeskService } = await load("desk/service.ts");
const { deskRouter } = await load("api/desk.ts");
const { ControlCardsRepository } = await load("control-cards/repository.ts");
const { ControlCardsService } = await load("control-cards/service.ts");
const { controlCardsRouter } = await load("api/control-cards.ts");
const { createCardSources } = await load("control-cards/sources.ts");

const out = {};
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));

// ---- DB の口 (node:sqlite に TS 版の移行を全部当てる) ----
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
  let depth = 0;
  const queryable = (mode) => ({
    kind: "sqlite", mode,
    query: async (sql, params = []) => raw.prepare(sql).all(...params).map((row) => ({ ...row })),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
    transaction: async (run) => run(queryable(mode)),
  });
  return {
    ...queryable(undefined),
    closed: false,
    close: async () => undefined,
    transaction: async (run, options) => {
      if (depth > 0) return run(queryable(options?.mode ?? "read"));
      depth += 1;
      raw.exec(options?.mode === "write" ? "BEGIN IMMEDIATE" : "BEGIN");
      try { const r = await run(queryable(options?.mode ?? "read")); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; } finally { depth -= 1; }
    },
  };
}
function freshDb() {
  const raw = new DatabaseSync(":memory:");
  schema.applyMigrations(betterSqlite(raw));
  return raw;
}

// ---- 表の形 ----
{
  const db = freshDb();
  out.schema = {
    columns: db.prepare("PRAGMA table_info(desk_requests)").all().map((c) => ({ ...c })),
    indexes: db.prepare("SELECT name FROM sqlite_master WHERE type = 'index' AND tbl_name = 'desk_requests' AND sql IS NOT NULL ORDER BY name").all().map((r) => r.name),
  };
}

// ---- 純関数 ----
const emoji = "😀";
out.policy = {
  web_request_key: ["abcdefgh", "abcdefg", "abc_def-12", "a".repeat(100), "a".repeat(101), "abcdefg!", "", "ＡＢＣＤＥＦＧＨ"]
    .map((id) => ({ id, key: policy.webRequestKey(id) })),
  discord_request_key: [["1", "2"], ["123456789012345678", "987654321098765432"], ["", "2"], ["1", "x"], ["1".repeat(25), "2"], ["1".repeat(26), "2"]]
    .map(([guild, message]) => ({ guild, message, key: policy.discordRequestKey(guild, message) })),
  origin_of_request_key: ["web:abcdefgh", "web:abc", "discord:1:2", "discord:1:", "discord:a:2", "slack:1", "web:abcdefgh!", "discord:1:2:3"]
    .map((key) => ({ key, origin: policy.originOfRequestKey(key) })),
  parse_desk_message: ["[codex] 直して", "  [CLAUDE]   本文  ", "[Codex]本文", "本文 [codex]", "[codexx] 本文", "", "   ", "[codex]", "　[codex]　全角　"]
    .map((text) => ({ text, result: policy.parseDeskMessage(text) })),
  desk_body_problem: ["", "   \n ", "依頼", "a".repeat(16000), "a".repeat(16001), emoji.repeat(16000), emoji.repeat(16001), " " + "a".repeat(16000) + " "]
    .map((body) => ({ body_length: body.length, body: body.length > 64 ? null : body, kind: body.length > 64 ? (body.includes(emoji) ? "emoji" : "a") : null, problem: policy.deskBodyProblem(body) })),
  can_transition: policy.DESK_STATES.flatMap((from) => policy.DESK_STATES.map((to) => ({ from, to, ok: policy.canTransition(from, to) }))),
  is_terminal: policy.DESK_STATES.map((state) => ({ state, terminal: policy.isTerminal(state) })),
  decide_submission: [
    { existing: null, incoming: { body: "a", provider: "claude" } },
    { existing: { body: "a", provider: "claude", requested_project: null }, incoming: { body: " a ", provider: "claude" } },
    { existing: { body: "a", provider: "claude", requested_project: null }, incoming: { body: "a", provider: "codex" } },
    { existing: { body: "a", provider: "claude", requested_project: null }, incoming: { body: "b", provider: "claude" } },
    { existing: { body: "a", provider: "claude", requested_project: "cc" }, incoming: { body: "a", provider: "claude", project: " CC " } },
    { existing: { body: "a", provider: "claude", requested_project: "cc" }, incoming: { body: "a", provider: "claude" } },
    { existing: { body: "a", provider: "claude", requested_project: null }, incoming: { body: "a", provider: "claude", project: "  " } },
    { existing: { body: "a", provider: "claude", requested_project: null }, incoming: { body: "a", provider: "claude", project: "cc" } },
  ].map((c) => ({ ...c, decision: policy.decideSubmission(c.existing, c.incoming) })),
};
const projects = [
  { code: "Cc", name: "Concordia", repoPath: "/repos/Concordia" },
  { code: "Ac", name: "Actio", repoPath: "/repos/Actio" },
  { code: "Mm", name: "Memoria", repoPath: "/repos/Memoria" },
  { code: "Dup", name: "Concordia", repoPath: "/repos/Dup" },
];
out.routing = {
  projects,
  resolve: [
    ["[Cc] 直して", null], ["[ cc ] 直して", null], ["[Actio] 依頼", null], ["actio の画面を直す", null], ["Actioの画面を直す", null],
    ["ac と mm を直す", null], ["memoria、直す", null], ["「memoria」を直す", null], ["concordia を直す", null], ["依頼だけ", null],
    ["依頼", "mm"], ["[Cc] 依頼", "ac"], ["[ ] actio", null], ["[unknown] actio", null], ["mm.", null], ["mm-x の件", null], ["ac\tmm", null],
    ["　[Cc]　依頼", null], ["MEMORIA 直す", null],
  ].map(([body, override]) => ({ body, override, code: routing.resolveDeskProject(body, projects, override)?.code ?? null })),
  task_title: ["  一行目\r\n二行目", "一行目\n二行目", emoji.repeat(130), "あ".repeat(121) + "\n次", "\n\n  先頭が空\n", "単独"]
    .map((body) => ({ body, title: routing.deskTaskTitle(body) })),
};
const request = (patch) => ({
  id: "0123456789abcdef", request_key: "web:abcdefgh", origin: "web", requester: "web", provider: "claude", body: "依頼の本文",
  state: "accepted", spawn_id: null, session_id: null, launch_deadline_at: null, error: null, discord_thread_id: null,
  created_at: 1, updated_at: 1, revision: 1, routing_enabled: 1, task_reference: null, routing_issue: null, ...patch,
});
out.notices = {
  thread_name: [
    request({}), request({ body: "  改行\n\tを  潰す  " }), request({ body: "あ".repeat(100) }), request({ id: "短い", body: emoji.repeat(50) }),
    request({ body: "x".repeat(59) + emoji }),
  // String#slice はサロゲートの組の途中で切ることがある。JSON の UTF-8 に載せられないので孤立した半分は U+FFFD にして書く
  // (C++ 版は組ごと落とす。テストは U+FFFD を除いて比べる)
  ].map((r) => ({ id: r.id, body: r.body, name: notices.deskThreadName(r).toWellFormed() })),
  accepted: [request({}), request({ routing_enabled: 0 })].map((r) => ({ id: r.id, routing_enabled: r.routing_enabled, text: notices.acceptedNotice(r, "https://cc.example.com/desk?request=" + r.id) })),
  state: [
    request({ routing_issue: "project", error: "依頼の対象プロジェクトを選ぶ" }),
    request({ routing_issue: "delivery", error: null }),
    request({ state: "finished", task_reference: "actio:t1" }),
    request({ state: "finished" }),
    request({ state: "accepted", task_reference: "actio:t1" }),
    request({ state: "accepted" }),
    request({ state: "launch_unknown" }),
    request({ state: "launch_failed", error: null }),
    request({ state: "launch_failed", error: "e".repeat(600) }),
  ].map((r) => ({ request: { state: r.state, error: r.error, routing_issue: r.routing_issue, task_reference: r.task_reference }, text: notices.stateNotice(r, null) })),
  card: [
    ["opened", { card_kind: "human_judgment", summary: "選ぶ", link: "https://cc/desk?request=r", close_reason: null }],
    ["opened", { card_kind: "human_action", summary: "確かめる", link: null, close_reason: null }],
    ["closed", { card_kind: "human_action", summary: "確かめる", link: "x", close_reason: "source_resolved" }],
  ].map(([kind, card]) => ({ kind, card, text: notices.cardNotice(kind, card) })),
};

// ---- 受付と人の操作 (DeskService) ----
{
  let seq = 0;
  let now = 1000;
  const repo = new DeskRepository(dbPort(freshDb()));
  let enabled = true;
  const service = new DeskService(repo, {
    now: () => now, id: () => `req-${++seq}`, isEnabled: () => enabled, projects: () => projects,
  });
  const steps = [];
  const row = (r) => (r ? {
    id: r.id, request_key: r.request_key, origin: r.origin, requester: r.requester, provider: r.provider, body: r.body, state: r.state,
    spawn_id: r.spawn_id, error: r.error, created_at: r.created_at, updated_at: r.updated_at, revision: r.revision, routing_enabled: r.routing_enabled,
    requested_project: r.requested_project, project_code: r.project_code, task_reference: r.task_reference, routing_issue: r.routing_issue,
    delivery: r.delivery, retry_at: r.retry_at,
  } : null);
  const submit = async (input) => {
    const outcome = await service.submit(input);
    steps.push({ op: "submit", input, kind: outcome.kind, problem: outcome.problem ?? null, request: row(outcome.request) });
    now += 10;
  };
  await submit({ requestKey: "web:abcdefgh-1", requester: " web ", provider: "codex", body: "  依頼1  " });
  await submit({ requestKey: "web:abcdefgh-1", requester: "web", provider: "codex", body: "依頼1" });
  await submit({ requestKey: "web:abcdefgh-1", requester: "web", provider: "claude", body: "依頼1" });
  await submit({ requestKey: "web:short", requester: "web", provider: "claude", body: "依頼" });
  await submit({ requestKey: "discord:1:2", requester: "", provider: "claude", body: "  " });
  await submit({ requestKey: "discord:1:2", requester: "x".repeat(250), provider: "claude", body: "依頼2", project: " Mm " });
  await submit({ requestKey: "discord:1:2", requester: "y", provider: "claude", body: "依頼2", project: "mm" });
  await submit({ requestKey: "discord:1:2", requester: "y", provider: "claude", body: "依頼2" });
  enabled = false;
  await submit({ requestKey: "web:abcdefgh-1", requester: "web", provider: "codex", body: "依頼1" });
  await submit({ requestKey: "web:abcdefgh-2", requester: "web", provider: "codex", body: "依頼3" });
  enabled = true;
  await submit({ requestKey: "web:abcdefgh-3", requester: "web", provider: "claude", body: "依頼4" });
  // 振り分けが対象を決められなかった (routing_issue = project) 依頼の対象を人が選ぶ
  const select = async (id, code) => {
    const result = await service.selectProject(id, code);
    steps.push({ op: "selectProject", id, code, request: row(result) });
    now += 10;
  };
  const retry = async (id) => {
    const result = await service.retryLaunch(id);
    steps.push({ op: "retryLaunch", id, request: row(result) });
    now += 10;
  };
  const transition = async (id, patch) => {
    const current = await repo.find(id);
    const result = await repo.transition(current, patch, now);
    steps.push({ op: "transition", id, patch, request: row(result) });
    now += 10;
  };
  await select("req-1", "cc");
  await transition("req-1", { routing_issue: "project", error: "依頼の対象プロジェクトを選ぶ" });
  await select("req-1", "nope");
  await select("req-1", " CC ");
  await select("req-1", "ac");
  await retry("req-1");
  await transition("req-1", { state: "launching", spawn_id: "task-1" });
  await transition("req-1", { state: "launch_failed", routing_issue: "launch", error: "失敗" });
  await transition("req-1", { state: "running" });
  await retry("req-1");
  await retry("req-1");
  await retry("missing");
  await transition("req-2", { state: "finished" });
  await transition("req-2", { state: "accepted" });
  const listed = async (limit) => {
    const rows = await service.list(limit);
    steps.push({ op: "list", limit: limit ?? null, ids: rows.map((r) => r.id) });
  };
  await listed();
  await listed(0);
  await listed(1);
  await listed(500);
  const issues = await repo.routingIssues();
  steps.push({ op: "routingIssues", ids: issues.map((r) => r.id) });
  out.service = steps;
}

// ---- 依頼のカードの元 (sources.ts の deskIssues) ----
{
  const issues = [
    { id: "r1", routing_issue: "project", error: null, project_code: null, created_at: 5 },
    { id: "r 2", routing_issue: "launch", error: "失敗", project_code: "Cc", created_at: 6 },
    { id: "r3", routing_issue: "delivery", error: "確かめる", project_code: "Ac", created_at: 7 },
  ];
  const sources = createCardSources(dbPort(freshDb()), {
    projectOf: async () => null, webUrl: (path) => `https://cc.example.com${path}`, activeSessions: async () => [],
    deskIssues: async () => issues,
  });
  const readings = await sources.read();
  out.card_sources = readings.filter((r) => r.kind.startsWith("desk-")).map((r) => ({ kind: r.kind, readable: r.readable, items: plain(r.items) }));
}

// ---- /v1/desk の口 ----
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
  if (!route) return { status: 404, body: null, headers: {} };
  const responseHeaders = {};
  const c = {
    req: {
      method: request.method, url: url.href,
      query: (k) => url.searchParams.get(k) ?? undefined,
      param: (k) => match(route.path, path)[k],
      header: () => undefined,
      json: async () => JSON.parse(request.body ?? ""),
    },
    header: (k, v) => { responseHeaders[k.toLowerCase()] = v; },
    json: (body, status = 200) => ({ status, body, headers: { ...responseHeaders } }),
  };
  const middleware = app.middleware.flatMap((m) => m.handlers);
  const run = async (index) => {
    if (index >= middleware.length) return route.handler(c);
    let inner;
    const result = await middleware[index](c, async () => { inner = await run(index + 1); });
    return result ?? inner;
  };
  return run(0);
}
{
  let seq = 0;
  let now = 2000;
  const raw = freshDb();
  const repo = new DeskRepository(dbPort(raw));
  const cardsRepo = new ControlCardsRepository(dbPort(raw));
  let enabled = true;
  const service = new DeskService(repo, { now: () => now, id: () => `req-${++seq}`, isEnabled: () => enabled, projects: () => projects });
  const cardsService = new ControlCardsService(cardsRepo, { markDone: async () => null }, () => now);
  const summary = (card) => ({ id: card.id, card_kind: card.card_kind, summary: card.summary, state: card.state, priority: card.priority, raised_at: card.raised_at, closed_at: card.closed_at });
  const app = deskRouter({ service, cardsForRequest: async (id) => (await cardsService.byDeskRequest(id)).map(summary) });
  const steps = [];
  const send = async (method, target, body, note) => {
    const response = await call(app, { method, target, body: body === undefined ? undefined : typeof body === "string" ? body : JSON.stringify(body) });
    steps.push({ method, target, body: body === undefined ? null : body, enabled, note: note ?? null, status: response.status, response: plain(response.body), cache: response.headers["cache-control"] ?? null });
    now += 10;
  };
  await send("POST", "/requests", { client_request_id: "abcdefgh-1", body: "依頼", provider: "codex" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-1", body: "依頼", provider: "codex" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-1", body: "別", provider: "codex" });
  await send("POST", "/requests", { request_key: "discord:1:2", body: "依頼", requester: "999" });
  await send("POST", "/requests", { client_request_id: "x", body: "a" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-1", request_key: "discord:1:2", body: "a" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "   " });
  await send("POST", "/requests", { body: "a" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "a", extra: 1 });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "a", provider: "gpt" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "" });
  await send("POST", "/requests", "not json");
  await send("POST", "/requests", { request_key: "slack:1", body: "a" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "対象付き", project: "  Mm  " });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "対象付き", project: "mm" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-9", body: "対象付き", project: "   " });
  enabled = false;
  await send("POST", "/requests", { client_request_id: "abcdefgh-1", body: "依頼", provider: "codex" });
  await send("POST", "/requests", { client_request_id: "abcdefgh-7", body: "a" });
  enabled = true;
  await send("GET", "/requests");
  await send("GET", "/requests?limit=1");
  await send("GET", "/requests?limit=abc");
  await send("GET", "/requests?limit=0");
  await send("GET", "/requests/req-1");
  await send("GET", "/requests/none");
  // 対象を選ぶ (routing_issue = project にしてから)
  {
    const current = await repo.find("req-1");
    await repo.transition(current, { routing_issue: "project", error: "依頼の対象プロジェクトを選ぶ" }, now);
    await cardsRepo.open("card-p1", { source_kind: "desk-project-selection", source_key: "desk:req-1", summary: "依頼の対象プロジェクトを選ぶ", raised_at: 2000, session_id: null, project: null, link: "/desk?request=req-1" }, now);
  }
  await send("GET", "/requests/req-1", undefined, "routing_issue project + card");
  await send("POST", "/requests/req-1/project", { project: "nope" });
  await send("POST", "/requests/req-1/project", { project: "" });
  await send("POST", "/requests/req-1/project", { project: "mm", extra: 1 });
  await send("POST", "/requests/req-1/project", "x");
  await send("POST", "/requests/req-1/project", { project: " MM " });
  await send("POST", "/requests/req-1/project", { project: "mm" });
  await send("POST", "/requests/req-1/retry-launch");
  {
    const current = await repo.find("req-1");
    await repo.transition(current, { state: "launching", spawn_id: "task-1", routing_issue: null }, now);
    const launching = await repo.find("req-1");
    await repo.transition(launching, { state: "launch_failed", routing_issue: "launch", error: "失敗" }, now);
  }
  await send("POST", "/requests/req-1/retry-launch", undefined, "routing_issue launch");
  await send("POST", "/requests/req-1/retry-launch");
  await send("POST", "/requests/none/retry-launch");
  await send("POST", "/requests/req-1/claim", { session_id: "" });
  await send("POST", "/requests/req-1/claim", { session_id: "s", extra: 1 });
  await send("POST", "/requests/req-1/claim", { session_id: "runner-1" });
  await send("GET", "/requests/req-1");
  out.routes = steps;
}

// ---- 管制カードの人の捌き (PATCH /v1/control/cards/:id) ----
{
  const raw = freshDb();
  const repo = new ControlCardsRepository(dbPort(raw));
  const closeHuman = { markDone: async (card, actor) => {
    if (card.source_kind !== "human-command" || card.state !== "open") return null;
    const { clipText } = await load("control-cards/card-domain.ts");
    if (!await repo.close(card.id, `done_by:${clipText(actor, 100)}`, 5)) return null;
    return repo.find(card.id);
  } };
  const service = new ControlCardsService(repo, closeHuman, () => 5);
  const opened = [
    ["ask-1", { source_kind: "ask-card", source_key: "ask-card:1", summary: "質問", raised_at: 1, session_id: "s1", project: "Cc", link: "/sessions/s1" }],
    ["card-1", { source_kind: "human-command", source_key: "7:0", summary: "gh auth login", raised_at: 1, session_id: "s1", project: "Cc", link: "/sessions/s1", human_action: "`gh auth login`" }],
    ["kz-1", { source_kind: "kaizen-proposal", source_key: "kaizen:1", summary: "改善", raised_at: 1, session_id: null, project: null, link: null }],
    ["desk-1", { source_kind: "desk-routing-issue", source_key: "desk:r1", summary: "確かめる", raised_at: 1, session_id: null, project: "Cc", link: "/desk?request=r1" }],
  ];
  const cards = {};
  for (const [id, item] of opened) cards[id] = plain(await repo.open(id, item, 1));
  const app = controlCardsRouter({ service });
  const steps = [];
  const patch = async (id, body) => {
    const response = await call(app, { method: "PATCH", target: `/cards/${id}`, body: typeof body === "string" ? body : JSON.stringify(body) });
    steps.push({ id, body, status: response.status, response: plain(response.body) });
  };
  await patch("ask-1", { priority: "high", assignee: "neco", remind_at: "2026-11-25T09:00:00+09:00", reminder_text: "朝に", group: "" });
  await patch("ask-1", { state: "closed" });
  await patch("ask-1", {});
  await patch("ask-1", { done: false });
  await patch("ask-1", { done: true });
  await patch("ask-1", { assignee: null, remind_at: null, reminder_text: "  ", group: " まとめ ", actor: " neco " });
  await patch("ask-1", { remind_at: "2026-11-25T09:00:00.123456Z" });
  await patch("ask-1", { remind_at: "2026-11-25T09:00:00+0900" });
  await patch("ask-1", { remind_at: "2026-11-25T09:00+09:00" });
  await patch("ask-1", { remind_at: "2026-02-30T09:00:00Z" });
  await patch("ask-1", { priority: "urgent" });
  await patch("ask-1", { assignee: "x".repeat(101) });
  await patch("ask-1", { done: "yes" });
  await patch("ask-1", "null");
  await patch("desk-1", { done: true });
  await patch("desk-1", { priority: "low", actor: "web-user" });
  await patch("kz-1", { done: true, actor: "neco" });
  await patch("kz-1", { priority: "low" });
  await patch("card-1", { done: true, actor: "neco" });
  await patch("card-1", { done: true });
  await patch("missing", { priority: "low" });
  out.card_patch = { opened: cards, steps };
}

process.stdout.write(`${JSON.stringify(out, null, 2)}\n`);
