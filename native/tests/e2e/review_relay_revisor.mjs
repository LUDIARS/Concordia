#!/usr/bin/env node
// Domain: review-relay
// 離れた所の Revisor の様子を読み、審査を頼んで結果を受けるまでの、本物の実行ファイルの通し (Linux だけ、手で動かす)。
// 本物: 管制 2 つ (別の組織)・ワーカー・Revisor のサーバーと審査のワーカー・それぞれの DB・127.0.0.1 の接続。
// 偽物: 審査の中の解析 (Revisor の試験の物)。TLS の入り口と Cernere は使わない。「審査の頼みも任せる」は、画面のログインの代わりに、止めた管制の試験用の DB に直に書く。
//
//   node native/tests/e2e/review_relay_revisor.mjs --concordia <concordia> --worker <concordia-worker> --revisor <Revisor の checkout> --bin <Revisor の build>/revisor-native
import { spawn } from "node:child_process";
import { randomBytes } from "node:crypto";
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { pathToFileURL } from "node:url";

const option = (name) => { const at = process.argv.indexOf(`--${name}`); if (at === -1) throw new Error(`--${name} が要る`); return resolve(process.argv[at + 1]); };
const [concordia, workerPath, revisorRoot] = [option("concordia"), option("worker"), option("revisor")];
const revisor = (path) => import(pathToFileURL(join(revisorRoot, "native/tests/serve", path)).href);
const { cleanUp, expect, finish, freePort, load, root, serve, waitFor, WORKFLOW_TOKEN } = await revisor("harness.mjs");
const { free, hold, move } = await revisor("review-fixture.mjs");
const { readSettings, writeSettings } = await load("src/config.mjs");

const random = () => randomBytes(32).toString("hex");
const children = new Set();
const logs = [];
function start(program, directory, env) {
  const child = spawn(program, [], { cwd: directory, env: { PATH: "/usr/bin:/bin", HOME: directory, ...env }, stdio: ["ignore", "pipe", "pipe"] });
  children.add(child);
  for (const stream of [child.stdout, child.stderr]) stream.on("data", (text) => logs.push(String(text)));
  child.once("exit", () => children.delete(child));
  return child;
}
const stop = (child, signal = "SIGTERM") => new Promise((done) => { if (child.exitCode !== null || child.signalCode) return done(); child.once("exit", done); child.kill(signal); });

// 組織 1 つ: 管制・トークンの登録簿・台帳・写しは、ほかの組織と分けて持つ
class Organization {
  constructor(name) {
    this.name = name;
    this.directory = join(root, name);
    for (const folder of ["", "db", "epoch"]) mkdirSync(join(this.directory, folder), { recursive: true });
    this.admin = random();
    this.secrets = { CONCORDIA_SECRET_KEY: randomBytes(32).toString("base64"), CONCORDIA_ADMIN_TOKEN: this.admin, CONCORDIA_SESSION_RUN_SECRET: random() };
  }
  async open() {
    [this.port, this.gate, this.federation] = [await freePort(), await freePort(), await freePort()];
    await this.run();
    await this.call("POST", "/v1/federation/sites", { site_id: "head-office" });
    const made = await this.call("POST", "/v1/admin/worker-tokens/control/issue", { site: "head-office" });
    this.worker = made.value.worker;
    this.token = made.value.token;
    return this;
  }
  async run() {
    this.child = start(concordia, this.directory, { CONCORDIA_MODE: "org", CONCORDIA_HOST: "127.0.0.1", CONCORDIA_PORT: String(this.port), CONCORDIA_DB_CREATE: "1", CONCORDIA_DB_PATH: join(this.directory, "db/cc.db"),
      ...this.secrets, CONCORDIA_FEDERATION_LISTEN: "1", CONCORDIA_FEDERATION_LISTEN_HOST: "127.0.0.1", CONCORDIA_FEDERATION_LISTEN_PORT: String(this.federation), CONCORDIA_SESSION_RUNS: "1",
      CONCORDIA_SESSION_RUN_EPOCH_PATH: join(this.directory, "epoch/epoch.json"), CONCORDIA_WORKER_GATE_URL: this.url, CONCORDIA_WORKER_GATE_PORT: String(this.gate), CONCORDIA_LOCAL_WORKER_ENROLLMENT: "1",
      CONCORDIA_STATE_MIRROR_DB_PATH: join(this.directory, "db/mirror.db"), CONCORDIA_REVIEW_RELAY: "1" });
    const up = await waitFor(async () => { try { return (await this.call("GET", "/v1/session-runs/ledger")).status === 200; } catch { return this.child.exitCode !== null ? "gone" : false; } }, 30_000);
    if (up !== true) throw new Error(`${this.name} の管制が始まらない\n${logs.join("")}`);
  }
  get url() { return `http://127.0.0.1:${this.gate}`; }
  // 画面のログインの代わり。試験用の DB だけに書く
  async trust() {
    await stop(this.child);
    const db = new DatabaseSync(join(this.directory, "db/cc.db"));
    db.prepare("UPDATE worker_tokens SET reviews=1 WHERE worker=?").run(this.worker);
    db.close();
    await this.run();
  }
  async call(method, path, body, headers = { "x-concordia-admin-token": this.admin }) {
    const { request } = await import("node:http");
    return new Promise((done, failed) => {
      const sent = request({ host: "127.0.0.1", port: this.port, path, method, headers: { ...headers, "content-type": "application/json" } }, async (response) => {
        const text = Buffer.concat(await response.toArray()).toString();
        done({ status: response.statusCode, value: text ? JSON.parse(text) : null });
      });
      sent.on("error", failed);
      sent.end(body ? JSON.stringify(body) : undefined);
    });
  }
  // トークンを出して、口へ直に頼む
  async knock(token, worker, call, body) {
    const response = await fetch(`${this.url}/worker/call`, { method: "POST", headers: { authorization: `Bearer ${token}`, "x-concordia-worker": worker }, body: JSON.stringify({ v: 2, id: "a", call, params: { body } }) });
    return { status: response.status, value: await response.json().catch(() => null) };
  }
  work(name, { token = this.token, worker = this.worker, url = this.url, more = {} } = {}) {
    const directory = join(this.directory, name);
    mkdirSync(directory, { recursive: true });
    return start(workerPath, directory, { CONCORDIA_WORKER_NAME: worker, CONCORDIA_WORKER_TOKEN: token, CONCORDIA_WORKER_CONTROL_URL: url, CONCORDIA_WORKER_ENDPOINT: join(directory, "w.sock"),
      CONCORDIA_WORKER_STATE_PATH: join(directory, "w.db"), CONCORDIA_WORKER_EXCHANGE_CREDENTIAL: random(), CONCORDIA_WORKER_STATE: "1", ...more });
  }
  order(worker, kind, key, ask) { return this.call("POST", "/v1/admin/review-orders", { worker, kind, idempotencyKey: key, ask }); }
  async read(id) { return (await this.call("GET", `/v1/admin/review-orders/${id}`)).value.order; }
  states() { return this.call("GET", "/v1/admin/service-states"); }
}

const server = await serve("relay", { "Example/Free": free }, null, (environment) =>
  writeSettings({ ...readSettings(environment), anatomiaFolder: join(root, "Anatomia"), securityScanEnabled: false, costValidationSkipReview: true, costValidationSkipGenius: true,
    costValidationSkipAnatomiaDomain: true, concordiaContextEnabled: false }, Object.assign(environment, { REVISOR_NODE_ROOT: join(root, "node-root") })));
const ours = new Organization("org-a");
const theirs = new Organization("org-b");
try {
  await Promise.all([ours.open(), theirs.open()]);
  const truth = async (id) => (await server.send("GET", `/v1/local-prs/${id}`)).value.pullRequest;
  const here = { CONCORDIA_WORKER_REVISOR_URL: `http://127.0.0.1:${server.port}`, CONCORDIA_WORKER_REVISOR_TOKEN: WORKFLOW_TOKEN };
  const ask = { repository: "Example/Free", headRef: "feat/ready", title: "離れた所からの提出", body: "## 実装内容\n- 変更\n\n## 受け入れ条件\n- 動く" };
  const reached = (id, state, ms = 40_000) => waitFor(async () => { const order = await ours.read(id); return order.state === state && order; }, ms);

  // 任せる前は、頼めない
  expect("審査を任せていないワーカーには頼めない", (await ours.order(ours.worker, "submit", "before-trust", ask)).value.error === "worker_not_allowed");
  await Promise.all([ours.trust(), theirs.trust()]);
  let worker = ours.work("worker", { more: here });

  const source = async () => (await ours.states()).value.sources.find(({ source }) => source === "revisor");
  const first = await waitFor(async () => { const at = await source(); return at?.collection === "current" && !at.stale && at; }, 20_000);
  expect("離れた管制から、Revisor の様子が読める", first && first.items.length === 0 && first.workerId === ours.worker, first);
  expect("ログインの無い人には見せない", (await ours.call("GET", "/v1/admin/service-states", undefined, { "x-forwarded-for": "192.0.2.1", "cf-connecting-ip": "192.0.2.1" })).status !== 200);

  // 提出から結果まで。途中で子を落とす
  writeFileSync(hold, "");
  const made = await ours.order(ours.worker, "submit", "submit-0001", ask);
  expect("頼みを受ける", made.status === 202, made);
  const id = made.value.order.id;
  const going = await reached(id, "reviewing");
  expect("Revisor が受け付けた PR と head が分かる", going && going.pr.headSha === free.git("rev-parse", "feat/ready") && Number.isInteger(going.pr.number), going);
  await stop(worker, "SIGKILL");
  worker = ours.work("worker", { more: here });
  rmSync(hold);
  const done = await reached(id, "closed");
  const pr = await truth(going.pr.localPrId);
  expect("子が落ちても続き、結果は正本と同じ", done?.outcome === "passed" && pr.checkStatus === "test_ok" && pr.reviewedHeadSha === done.pr.headSha && pr.jobId === going.pr.jobId, [done, pr.checkStatus]);
  expect("同じ頼みは 2 つにならない", (await ours.order(ours.worker, "submit", "submit-0001", ask)).value.duplicate === true);
  const seen = await waitFor(async () => { const at = await source(); return at?.items[0]?.body.checkStatus === "test_ok" && at.items[0]; }, 20_000);
  expect("審査の結果が、状態の写しにも出る", seen?.body.headSha === pr.headSha, seen);

  // やり直しと、断り
  const again = (await ours.order(ours.worker, "review", "review-0001", { localPrId: pr.id, headSha: pr.headSha })).value.order;
  const nowhere = (await ours.order(ours.worker, "submit", "submit-0002", { ...ask, headRef: "feat/none" })).value.order;
  const redone = await reached(again.id, "closed");
  const after = await truth(pr.id);
  expect("審査をやり直して、新しい審査の結果を返す", redone?.outcome === "passed" && after.jobId !== pr.jobId && redone.pr.jobId === after.jobId, [redone, after.jobId, pr.jobId]);
  const refused = await reached(nowhere.id, "closed");
  expect("頼めない枝は、符号だけの理由で断る", refused?.outcome === "failed" && /^[A-Za-z_]+$/.test(refused.reason), refused);
  move("moved\n");
  await server.submit("feat/ready");
  const stale = (await ours.order(ours.worker, "review", "review-0002", { localPrId: pr.id, headSha: pr.headSha })).value.order;
  expect("頼んだ時と head が違えば、審査しない", (await reached(stale.id, "closed"))?.reason === "head_moved");
  expect("マージはしない", (await truth(pr.id)).status === "open");

  // 別の組織
  const items = async () => JSON.stringify([(await source()).items.map(({ subject, revision }) => [subject, revision]), (await ours.states()).value.sources.map(({ workerId }) => workerId).sort(), (await ours.call("GET", "/v1/admin/review-orders")).value.orders]);
  await waitFor(async () => (await source()).items[0].body.headSha !== pr.headSha && (await truth(pr.id)).checkStatus === "test_ok", 30_000);
  await new Promise((next) => setTimeout(next, 3000));
  const work = JSON.stringify({ contract: "cc-review-relay/1", op: "work" });
  const before = await items();
  expect("正しい組織のトークンは、状態の報告も審査の頼みも通る", (await ours.knock(ours.token, ours.worker, "state", "{}")).status === 200 && (await ours.knock(ours.token, ours.worker, "review", work)).value.status === 200);
  for (const name of [theirs.worker, ours.worker]) {
    const answers = [await ours.knock(theirs.token, name, "state", "{}"), await ours.knock(theirs.token, name, "review", work)];
    expect(`別の組織のトークンは、どちらも断る (名乗りは${name === ours.worker ? "こちらの名前" : "向こうの名前"})`, answers.every(({ status }) => status === 401), answers);
  }
  const stranger = theirs.work("crossed", { url: ours.url, more: here });
  await new Promise((next) => setTimeout(next, 5000));
  expect("別の組織のワーカーを本物の実行ファイルでつないでも、写しも頼みも変わらない", (await items()) === before);
  await stop(stranger);
  expect("こちらの頼みは、向こうの管制からは見えない", (await theirs.call("GET", "/v1/admin/review-orders")).value.orders.length === 0 && (await theirs.states()).value.sources.length === 0);
  expect("Revisor の鍵は、管制の DB にもログにも無い", !logs.join("").includes(WORKFLOW_TOKEN) && ["db/cc.db", "db/cc.db-wal", "db/mirror.db", "db/mirror.db-wal"].map((file) => join(ours.directory, file)).filter(existsSync).every((file) => !readFileSync(file).includes(WORKFLOW_TOKEN)));
  await stop(worker);
} catch (error) {
  expect(`途中で止まった: ${error.stack}`, false, logs.slice(-20));
} finally {
  rmSync(hold, { force: true });
  await Promise.all([...children].map((child) => stop(child)));
  await server.stop();
  cleanUp();
}
finish("review relay");
