// P9 の 5 段め、CDGD のマネジメントと自走ループの遮断器の期待値を TS 版で書き出す (計画の決定 63)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/management.mjs > native/parity/fixtures/management.json
// 動かすのは TS 版そのもの: src/api/{management,autonomous-loop}.ts の口・src/management の service と遮断器・src/discord/management.ts のカード。
// 払い出しは C++ 版ではタスク台帳へ積むので、ここでは TS 版の service の遷移だけを同じ形で呼ぶ (advance・claim・launch_failed)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const load = (path) => import(new URL(path, new URL("../../../src/", import.meta.url)).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { createHash } = await import("node:crypto");
const { ManagementRepository } = await load("management/repository.ts");
const { ManagementService } = await load("management/service.ts");
const { CircuitBreakerRepository } = await load("management/circuit-breaker-repo.ts");
const { CircuitBreakerService } = await load("management/circuit-breaker-service.ts");
const { formatBreakerAlert } = await load("management/circuit-breaker.ts");
const { managementRouter, managementAdminRouter } = await load("api/management.ts");
const { autonomousLoopRouter } = await load("api/autonomous-loop.ts");
const { managementCard } = await load("discord/management.ts");

let now = Date.parse("2026-12-24T00:00:00.000Z");
let sequence = 0;
const uuid = () => `00000000-0000-4000-8000-${String(++sequence).padStart(12, "0")}`;
const { db } = await openTsDb(load);
const repo = new ManagementRepository(db);
const breakerRepo = new CircuitBreakerRepository(db);
const breaker = new CircuitBreakerService(breakerRepo, {
  now: () => now, isCostBlocked: () => false, postAlert: async () => false, sessionLink: async () => null,
  // C++ 版はセッションの表を持たないので、走っている依頼を状態だけで数える
  countManagedRuns: async (tx) => (await tx.query("SELECT COUNT(*) AS n FROM management_requests WHERE state IN ('launching','launch_unknown','dispatched')"))[0].n,
});
const service = new ManagementService(repo, {
  now: () => now, id: uuid, newToken: () => `tok-${uuid()}`, hashToken: (t) => createHash("sha256").update(t).digest("hex"),
  inject: () => {}, liveSessions: async () => [], departmentExists: async (id) => id === "dept_1",
}, breaker);
const routers = [["/v1/admin/management", managementAdminRouter(service)], ["/v1/management", managementRouter(service)], ["/v1/autonomous-loop", autonomousLoopRouter(breaker)]];

const steps = [];
const http = async (method, target, body, token) => {
  const [prefix, router] = routers.find(([p]) => target.startsWith(p));
  let answer;
  try {
    answer = await callRoute(router, method, target.slice(prefix.length), body, { headers: token ? { authorization: `Bearer ${token}` } : {} });
  } catch (error) {
    if (!router.errorHandler) throw error;
    answer = router.errorHandler(error, { json: (value, status) => ({ status, body: JSON.stringify(value) }) });
  }
  const parsed = JSON.parse(answer.body);
  steps.push({ at: now, http: method, target, body: body ?? null, token: token ?? null, status: answer.status, answer: parsed });
  now += 1000;
  return parsed;
};
const advance = async (id, patch, kind, summary) => {
  const row = await repo.findRequest(id);
  const next = await repo.transaction(async (tx) => {
    const moved = await tx.transition(row, patch, now);
    if (moved) await service.appendLifecycle(moved, kind, summary, "system", tx);
    return moved;
  });
  steps.push({ at: now, advance: id, patch, kind, summary, answer: next });
  now += 1000;
};
const claim = async () => {
  const answer = await repo.transaction(async (txRepo, tx) => {
    for (const request of await txRepo.listRequestsByStates(["queued"], 20)) {
      const mission = await txRepo.findMission(request.mission_id);
      if (mission?.status !== "active") continue;
      return breaker.on(tx).admitManaged(request, async () => txRepo.transition(request, { state: "launching", error: null }, now));
    }
    return null;
  });
  steps.push({ at: now, claim: true, answer });
  now += 1000;
  return answer;
};
const launchFailed = async (id) => {
  await service.recordLaunchFailure(await repo.findRequest(id), "失敗", "起動に失敗しました");
  steps.push({ at: now, launch_failed: id, answer: await repo.findRequest(id) });
  now += 1000;
};
const reword = (text) => text.replaceAll("担当セッション:", "担当ランナー:").replaceAll("起動中・登録待ち", "起動中・受け取り待ち").replaceAll("セッション終了・成果未記録", "作業終了・成果未記録");
const deliver = async (mark = true) => {
  const items = await service.deliveries();
  const cards = items.map((item) => {
    const card = managementCard({ ...item.request, mission_name: item.mission_name, actions: item.actions });
    return JSON.parse(reword(JSON.stringify({ content: card.content, components: card.components, allowed_mentions: card.allowedMentions })));
  });
  steps.push({ at: now, deliver: true, answer: cards });
  if (mark) for (const item of items) await http("POST", `${A}/requests/${item.request.id}/delivery`, { revision: item.request.revision, message_id: `7${item.request.id.slice(-6)}` });
};
const alert = async () => {
  const next = await breakerRepo.nextAlert();
  if (next) await breakerRepo.markAlertDelivered(next.id, now);
  steps.push({ at: now, alert: true, answer: next ? formatBreakerAlert(next.reason, next.target, null) : null });
};
const later = (ms) => { now += ms; };

const A = "/v1/admin/management", M = "/v1/management", B = "/v1/autonomous-loop/circuit-breaker";
const mission = (over = {}) => ({ name: " CDGD ", project_codes: ["Cf", "Cc", "Cf"], goal: "g", allowed_kinds: ["discussion", "spec_change", "discussion"], human_gate_kinds: ["spec_change"], ...over });
// 任務
await http("GET", `${A}/missions`);
for (const body of [undefined, [], {}, mission({ name: "" }), mission({ name: "x".repeat(101) }), mission({ project_codes: [] }), mission({ project_codes: "Cf" }), mission({ project_codes: ["あ"] }),
  mission({ allowed_kinds: ["Bad"] }), mission({ allowed_kinds: [], human_gate_kinds: null }), mission({ allowed_kinds: undefined }), mission({ department_id: "nope" }), mission({ department_id: 5 }),
  mission({ max_open_requests: 0 }), mission({ max_open_requests: 1.5 }), mission({ daily_request_limit: 201 }), mission({ review_interval_minutes: "5" }), mission({ goal: 3 })]) {
  await http("POST", `${A}/missions`, body);
}
const { mission: { id: m1 }, token: t1 } = await http("POST", `${A}/missions`, mission({ department_id: " dept_1 ", requires_effect_check: true, max_open_requests: 2, daily_request_limit: 4 }));
const { mission: { id: m2 }, token: t2 } = await http("POST", `${A}/missions`, mission({ name: "ほか", human_gate_kinds: [], allow_ai_only_evidence: true, autonomous_evaluation: true, max_open_requests: 20 }));
await http("PATCH", `${A}/missions/nope`, { name: "x" });
await http("PATCH", `${A}/missions/${m1}`, { goal: "目標", review_interval_minutes: 5.0, id: "x", token_hash: "x" });
await http("PATCH", `${A}/missions/${m1}`, { goal: null });
await http("GET", `${A}/missions`);
// 変更の受付
const event = (key, over = {}) => ({ event_key: key, source: "cf", kind: "comment", project_code: "Cf", target_key: "variant/1", origin: "human", summary: " 重い ", ...over });
for (const body of [undefined, event(""), event("空 白"), event("a", { source: "Cf" }), event("a", { source: "cc" }), event("a", { kind: "c" }), event("a", { origin: "x" }), event("a", { summary: "x".repeat(2001) }),
  event("a", { observed_at: -1 }), event("a", { observed_at: "1" }), event("a", { ref_url: 5 }), event("a", { target_key: " " }), event("a", { target_key: "" , event_key: "ev-empty-target" })]) await http("POST", `${M}/events`, body);
const e1 = (await http("POST", `${M}/events`, event("cf:1", { ref_url: "https://x", observed_at: 5 }))).event.seq;
await http("POST", `${M}/events`, event("cf:1", { observed_at: 9 }));
await http("POST", `${M}/events`, event("cf:1", { summary: "別" }));
const e2 = (await http("POST", `${M}/events`, event("cf:2", { origin: "ai", target_key: null, parent_request_id: "p" }))).event.seq;
const e3 = (await http("POST", `${M}/events`, event("cc:3", { project_code: "Cc", origin: "system" }))).event.seq;
const e4 = (await http("POST", `${M}/events`, event("di:4", { project_code: "Di", source: "di" }))).event.seq;
// dots
for (const token of [undefined, "bad"]) await http("GET", `${M}/context`, undefined, token);
await http("GET", `${M}/context`, undefined, t1);
for (const query of ["", "?after=0", `?after=${e1}&limit=1`, "?limit=0", "?limit=x", "?after=-1", "?limit=501", "?after="]) await http("GET", `${M}/changes${query}`, undefined, t1);
const decision = (over = {}) => ({ decision_key: "d1", verdict: "wait", evidence_seqs: [e2, e1, e1], rationale: "様子見", ...over });
for (const body of [undefined, decision({ verdict: "request" }), decision({ evidence_seqs: [] }), decision({ evidence_seqs: [0] }), decision({ evidence_seqs: 5 }), decision({ evidence_seqs: [e4] }), decision({ rationale: "" }),
  decision({ evidence_seqs: Array.from({ length: 201 }, (_, i) => i + 1) }), decision(), decision(), decision({ rationale: "違う" })]) await http("POST", `${M}/decisions`, body, t1);
for (const seq of [0, e3, e4, e1, 1, 999]) await http("POST", `${M}/acknowledge`, { seq }, t1);
await http("POST", `${M}/acknowledge`, {}, t1);
// 依頼
const request = (key, over = {}) => ({ request_key: key, kind: "discussion", project_code: "Cf", target_key: "variant/1", purpose: "目的", completion_criteria: "条件", evidence_seqs: [e1], rationale: "理由", ...over });
for (const body of [undefined, request(""), request("r0", { purpose: " " }), request("r0", { kind: "merge" }), request("r0", { project_code: "Di" }), request("r0", { evidence_seqs: [e4] }), request("r0", { evidence_seqs: [e2] }),
  request("r0", { target_key: "空 白" })]) await http("POST", `${M}/requests`, body, t1);
const r1 = (await http("POST", `${M}/requests`, request("r1"), t1)).request.id;
await http("POST", `${M}/requests`, request("r1"), t1);
await http("POST", `${M}/requests`, request("r1", { purpose: "違う" }), t1);
const attached = (await http("POST", `${M}/requests`, request("r1b"), t2)).request.id;
const gated = (await http("POST", `${M}/requests`, request("g1", { kind: "spec_change", purpose: "x".repeat(500) }), t1)).request.id;
const r2 = (await http("POST", `${M}/requests`, request("r2", { target_key: "variant/2" }), t1)).request.id;
await http("POST", `${M}/requests`, request("r3", { target_key: "variant/3" }), t1);
for (const [key, token] of [["r1", t1], [r1, t1], ["r1", t2], [r1, t2], ["none", t1]]) await http("GET", `${M}/requests/${key}`, undefined, token);
await deliver();
await http("GET", `${A}/requests`);
await http("GET", `${A}/requests?mission_id=${m2}&limit=1`);
await http("GET", `${A}/requests?limit=9999`);
// 人の操作
for (const [id, action, body] of [[gated, "approve", {}], [gated, "nope", { actor: "k" }], ["none", "approve", { actor: "k" }], [gated, "accept", { actor: "k" }], [gated, "approve", { actor: "k", note: "よい" }], [gated, "approve", { actor: "k" }]]) {
  await http("POST", `${A}/requests/${id}/${action}`, body);
}
await http("POST", `${M}/requests`, request("r4", { target_key: "variant/4" }), t1);
// 払い出し・成果
await claim();
await advance(r1, { spawn_id: "task-1" }, "request_launching", "積みました");
await advance(r1, { state: "dispatched", session_id: "runner-1", error: null }, "request_dispatched", "受け取りました");
await http("POST", `${M}/requests`, request("r1c"), t2);
for (const [id, body] of [[r1, {}], [r1, { session_id: "x", summary: "s" }], ["none", { session_id: "x", summary: "s" }], [r2, { session_id: "x", summary: "s" }], [r1, { session_id: "runner-1", summary: "済み", refs: Array(21).fill("a") }],
  [r1, { session_id: "runner-1", summary: " 済み ", refs: ["https://a", " b "] }], [r1, { session_id: "runner-1", summary: "直し" }]]) await http("POST", `${M}/requests/${id}/outcome`, body);
await deliver();
await http("POST", `${A}/requests/${r1}/effect_confirmed`, { actor: "k" });
await http("POST", `${A}/requests/${r1}/accept`, { actor: "k" });
await http("POST", `${A}/requests/${r1}/effect_not_met`, { actor: "k", note: " " });
await claim();
await launchFailed(r2);
await deliver();
await http("GET", `${M}/context`, undefined, t1);
// dots の評価
const d1 = (await http("POST", `${M}/requests`, request("a1", { target_key: "auto/1", evidence_seqs: [e2] }), t2)).request.id;
for (const [key, body, token] of [["a1", { action: "approve" }, t2], ["a1", {}, t2], ["a1", { action: "accept" }, t2], ["a1", { action: "accept" }, t1], ["r1", { action: "accept" }, t1], ["a1", { action: "effect_confirmed" }, t2], ["a1", { action: "accept", evidence_seqs: null }, t2]]) {
  await http("POST", `${M}/requests/${key}/evaluate`, body, token);
}
await advance(d1, { state: "dispatched", session_id: "runner-2" }, "request_dispatched", "受け取りました");
await advance(d1, { state: "execution_finished", error: "途中で終わりました" }, "request_execution_finished", "終わりました");
await http("POST", `${M}/requests/${d1}/outcome`, { session_id: "runner-2", summary: "できた" });
await http("POST", `${M}/requests/a1/evaluate`, { action: "accept", evidence_seqs: [e4] }, t2);
await http("POST", `${M}/requests/a1/evaluate`, { action: "accept", evidence_seqs: [e1, e2], note: "確かめた" }, t2);
await http("POST", `${M}/requests/a1/evaluate`, { action: "effect_confirmed", evidence_seqs: [e1] }, t2);
await deliver(false);
// 停止・再開・回転
await http("POST", `${A}/missions/${m1}/stop`);
await http("POST", `${M}/requests`, request("r9", { target_key: "variant/9" }), t1);
await http("POST", `${M}/decisions`, decision({ decision_key: "d9" }), t1);
await claim();
await http("POST", `${A}/missions/${m1}/resume`);
const { token: t3 } = await http("POST", `${A}/missions/${m1}/token`);
await http("GET", `${M}/changes?limit=3`, undefined, t1);
await http("GET", `${M}/changes?after=0&limit=500`, undefined, t3);
await http("POST", `${A}/missions/none/stop`);
// 1 日の上限 (日本時間の日付で数える)
for (let i = 0; i < 3; i++) await http("POST", `${M}/requests`, request(`day-${i}`, { target_key: `day/${i}` }), t3);
later(16 * 3600_000);
await http("POST", `${M}/requests`, request("next-day", { target_key: "day/next" }), t3);
// 遮断器
await http("GET", B);
await alert();
await http("POST", `${B}/reset`);
const run = (id, over = {}) => ({ run_id: id, project_code: "Cf", target_key: "loop/1", ...over });
for (const body of [undefined, [], {}, run(""), run("x", { project_code: "" }), { source: "actio_sprint" }, { source: "other" }, run("x1", { session_id: "s 1" }), run("x1"), run("x1", { target_key: "loop/2" })]) await http("POST", `${B}/check`, body);
for (const [kind, body] of [["failure", run("none")], ["failure", run("x1", { session_id: "sess/1" })], ["failure", run("x1")], ["success", run("x1")]]) await http("POST", `${B}/${kind}`, body);
await http("POST", `${B}/check`, run("x1"));
await http("POST", `${B}/check`, run("x2"));
await http("POST", `${B}/success`, run("x2"));
await http("POST", `${B}/check`, run("x3"));
await http("POST", `${B}/check`, { source: "actio_sprint" });
await http("POST", `${M}/requests`, request("while-open", { target_key: "open/1" }), t3);
await claim();
await alert();
await alert();
for (const body of [{ unknown: 1 }, { concurrency_limit: 0 }, { cooldown_ms: 604800001 }, { consecutive_failures: "3" }, { cooldown_ms: 60000, trigger_rate_limit: 3 }]) await http("PATCH", `${B}/config`, body);
later(61_000);
await http("GET", B);
for (let i = 0; i < 4; i++) await http("POST", `${B}/check`, run(`rate-${i}`, { target_key: `rate/${i}` }));
await http("PATCH", `${B}/config`, { cooldown_ms: null, trigger_rate_limit: 100, concurrency_limit: 4 });
await http("POST", `${B}/reset`);
for (let i = 0; i < 4; i++) await http("POST", `${B}/check`, run(`con-${i}`, { target_key: `con/${i}` }));
await http("POST", `${B}/reset`);
await http("PATCH", `${B}/config`, { concurrency_limit: 1000 });
for (let i = 0; i < 3; i++) { await http("POST", `${B}/check`, run(`f-${i}`, { target_key: `f/${i}` })); await http("POST", `${B}/failure`, { run_id: `f-${i}`, session_id: null }); }
await http("POST", `${B}/reset`);
await http("POST", `${B}/trip`);
await http("POST", `${B}/trip`, run("ignored"));
await http("POST", `${B}/reset`);
await http("POST", `${B}/trip`, run("ignored", { target_key: "a`b", session_id: "s/1" }));
await http("POST", `${B}/trip`, { project_code: "Cf" });
for (let i = 0; i < 8; i++) await alert();
process.stdout.write(`${JSON.stringify({ steps }, null, 1)}\n`);
