// Domain: declarative-ui
// 画面の試験で使う Cc。本物の管制の Cc (別のプロセス) を、空の DB と、この場の偽の Cernere で動かす。外のサービスにはつながない。
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { randomBytes, randomUUID } from "node:crypto";
import { mkdtempSync, rmSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { FakeCernere, free_port, kPublicHost } from "../../native/tests/e2e/cernere.mjs";

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
export const HOST = kPublicHost;

export class Cc {
  constructor(program) { this.program = program; this.said = ""; }
  // more は足す設定。値が関数なら、この Cc を渡して決める
  async open(more = {}) {
    this.dir = mkdtempSync(join(tmpdir(), "cc-ui-"));
    this.dbPath = join(this.dir, "cc.db");
    this.cernere = await new FakeCernere().open();
    [this.port, this.frontPort] = [await free_port(), await free_port()];
    this.admin = randomBytes(24).toString("hex");
    this.env = {
      PATH: process.env.PATH, SystemRoot: process.env.SystemRoot, CONCORDIA_MODE: "org", CONCORDIA_PORT: String(this.port), CONCORDIA_DB_PATH: this.dbPath, CONCORDIA_DB_CREATE: "1", CONCORDIA_SECRET_KEY: randomBytes(32).toString("base64"), CONCORDIA_ADMIN_TOKEN: this.admin,
      CONCORDIA_LOOPS: "1", CONCORDIA_EVENT_FEED: "1", CONCORDIA_FRONT_URL: `http://127.0.0.1:${this.frontPort}`, CONCORDIA_FRONT_PORT: String(this.frontPort), CONCORDIA_DECLARATIVE_UI: "1", ...this.cernere.control_env(),
      ...Object.fromEntries(Object.entries(more).map(([name, one]) => [name, typeof one === "function" ? one(this) : one])),
    };
    for (const name of Object.keys(this.env)) if (this.env[name] === undefined) delete this.env[name];
    await this.start();
    this.cookie = (await this.call("GET", "/", undefined, { "cf-access-jwt-assertion": "alice" })).headers["set-cookie"][0].split(";")[0];
    this.user = this.cernere.user_id();
    return this;
  }
  async start() {
    this.child = spawn(this.program, [], { cwd: this.dir, env: this.env, stdio: ["ignore", "ignore", "pipe"] });
    this.child.stderr.on("data", (text) => { this.said += text; });
    this.gone = new Promise((done) => this.child.once("exit", done));
    for (const end = Date.now() + 30_000; ; await sleep(50)) {
      assert.ok(this.child.exitCode === null && Date.now() < end, `Cc が起動しない: ${this.said}`);
      if (await fetch(`http://127.0.0.1:${this.port}/v1/health`).then((a) => a.ok, () => false)) return;
    }
  }
  async stop() { this.child?.kill("SIGTERM"); await this.gone; }
  async close() {
    this.child?.kill("SIGKILL");
    await this.gone;
    await this.cernere?.close();
    rmSync(this.dir, { recursive: true, force: true, maxRetries: 5 });
  }
  // 公開ホストで Cernere にログインした管理者として、画面から呼ぶ。管理トークンを付けるなら more に this.asAdmin() を渡す
  call(method, path, body, { form, ...more } = {}) {
    return new Promise((done, fail) => {
      const own = method === "GET" ? {} : { origin: `https://${HOST}`, "sec-fetch-site": "same-origin", "content-type": "application/json" };
      http.request({ host: "127.0.0.1", port: this.port, method, path, headers: { host: HOST, ...(this.cookie ? { cookie: this.cookie } : {}), ...own, ...more } }, async (answer) => {
        const text = Buffer.concat(await answer.toArray()).toString();
        let read = text;
        try { read = JSON.parse(text); } catch { /* 画面 */ }
        done({ status: answer.statusCode, body: read, headers: answer.headers });
      }).on("error", fail).end(form ?? (body === undefined ? undefined : JSON.stringify(body)));
    });
  }
  asAdmin() { return { "x-concordia-admin-token": this.admin }; }

  // 画面の口。続けて呼べる数に限りがあるので、つなぎ直しながら使う
  async #enter() {
    if (!this.session || this.calls >= 15) { const told = await this.call("POST", "/ui/v1/connect", { contract: "cc-front/1", page: "試験" }); assert.equal(told.status, 200, JSON.stringify(told.body)); this.session = told.body.session; this.calls = 0; this.hello = told.body; }
    this.calls += 1;
    return this.session;
  }
  async read(op, input = {}) { const told = await this.call("POST", "/ui/v1/sync", { session: await this.#enter(), reads: [{ key: "one", op, input }] }); assert.equal(told.status, 200, `${op}: ${JSON.stringify(told.body)}`); return told.body.results[0]; }
  async act(op, input = {}) { return this.call("POST", "/ui/v1/act", { session: await this.#enter(), requestId: randomUUID(), op, input }); }
}
export const program = () => { const at = process.argv.indexOf("--concordia"); assert.ok(at > 0, "--concordia <本物の concordia> を渡す"); return resolve(process.argv[at + 1]); };
