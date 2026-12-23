// dots の PC で動く CDGD の MCP (src/mcp/management-server.ts) の期待値を TS 版で書き出す (計画の決定 66)。
//   MCP_DIR=<@modelcontextprotocol/sdk 1.30.0 と zod を入れた場所> node --experimental-transform-types --no-warnings native/parity/tools/management_mcp.mjs > native/parity/fixtures/management_mcp.json
// 本物の SDK の server へ JSON-RPC を 1 通ずつ渡し、返した物と Cc の口へ出した要求を残す。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { mcpDir: process.env.MCP_DIR } });
const load = (path) => import(new URL(path, new URL("../../../src/", import.meta.url)).href);
const { buildManagementServer, createManagementCaller } = await load("mcp/management-server.ts");
const { concordiaBaseUrl } = await load("config/service-urls.ts");

let respond = { status: 200, text: "{}" };
let asked = [];
const caller = createManagementCaller("http://cc.test//", "tok", async (url, init) => {
  asked.push({ url, method: init.method, headers: init.headers, body: init.body ?? null });
  if (respond.lost) throw new Error("reset");
  return new Response(respond.text, { status: respond.status });
}, { clientId: "id", clientSecret: "secret" });
const server = buildManagementServer(caller);
let answers = [];
const transport = { async start() {}, async close() {}, async send(message) { answers.push(message); } };
await server.connect(transport);

const steps = [];
const send = async (message, response = { status: 200, text: '{"a":[1,"あ"],"b":{}}' }) => {
  respond = response;
  asked = [];
  answers = [];
  transport.onmessage(structuredClone(message));
  for (let i = 0; i < 20; i += 1) await new Promise((resolve) => setImmediate(resolve));
  steps.push({ message, response, asked, answers: structuredClone(answers) });
};
let next = 0;
const rpc = (method, params, response) => send({ jsonrpc: "2.0", id: next++, method, ...(params === undefined ? {} : { params }) }, response);
const call = (name, args, response) => rpc("tools/call", { name, ...(args === undefined ? {} : { arguments: args }) }, response);

const client = { name: "test", version: "1" };
await rpc("initialize", { protocolVersion: "2025-06-18", capabilities: {}, clientInfo: client });
await send({ jsonrpc: "2.0", method: "notifications/initialized" });
await rpc("initialize", { protocolVersion: "1999-01-01", capabilities: {}, clientInfo: client });
await rpc("initialize", { protocolVersion: "2024-11-05", capabilities: {}, clientInfo: client });
await rpc("ping");
await rpc("tools/list");
await rpc("tools/list", { cursor: "x" });
await rpc("resources/list");
await rpc("prompts/list");
await rpc("no/such");
await send({ jsonrpc: "2.0", method: "notifications/none" });
await send({ jsonrpc: "2.0", id: 99, result: {} });
await call("nothing", {});
await call("read_management_context");
await call("read_management_context", {}, { status: 404, text: '{"error":"mission_not_found"}' });
await call("read_management_context", {}, { status: 502, text: "bad gateway" });
await call("read_management_context", {}, { status: 200, text: "plain" });
await call("read_management_context", { extra: 1 }, { lost: true });
await call("read_management_changes", {});
await call("read_management_changes", { after: 0, limit: 500 });
await call("read_management_changes", { after: -1, limit: 501 });
await call("read_management_changes", { after: 1.5 });
await call("read_management_changes", { after: "1" });
await call("read_management_changes", undefined);
const decision = { decision_key: "d1", verdict: "wait", evidence_seqs: [1, 2], rationale: "理由" };
await call("record_management_decision", decision);
await call("record_management_decision", { ...decision, more: true });
await call("record_management_decision", {});
await call("record_management_decision", { decision_key: "", verdict: "go", evidence_seqs: [], rationale: "x".repeat(4001) });
await call("record_management_decision", { ...decision, evidence_seqs: [0, 1.5, "a"] });
const request = { request_key: "r1", kind: "fix", project_code: "Cf", target_key: "cf:variant/1", purpose: "p", completion_criteria: "c", evidence_seqs: [3], rationale: "r" };
await call("submit_management_request", request);
await call("submit_management_request", { ...request, kind: "k", project_code: "x".repeat(65) });
await call("get_management_request", { key: "variant/1:#x あ()!'*" });
await call("get_management_request", { key: "" });
await call("evaluate_management_request", { key: "variant/1:#x", action: "effect_confirmed", evidence_seqs: [7], note: "n" });
await call("evaluate_management_request", { key: "k", action: "nope", note: "x".repeat(1001) });
await call("acknowledge_management_changes", { seq: 4 });
await call("acknowledge_management_changes", { seq: 0 });
await call("acknowledge_management_changes", { seq: 4 }, { status: 409, text: '{"error":"undecided_changes","message":"未判断"}' });
await rpc("tools/call", {});
await rpc("tools/call", undefined);

const bases = [{}, { CONCORDIA_BASE_URL: " " }, { CONCORDIA_BASE_URL: " https://cdgd.example// " }].map((env) => ({ env, base: concordiaBaseUrl(env) }));
process.stdout.write(`${JSON.stringify({ steps, bases }, null, 1)}\n`);
process.exit(0);
