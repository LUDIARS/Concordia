// Domain: session-runs
// 依頼から結果返却までの通しの試験 (spec/feature/session-run-relay.md 第 5 章)。手で動かす。CTest には入れていない。
//
//   node native/tests/e2e/session_run_loop.mjs --concordia <concordia> --worker <concordia-worker> --cernere <concordia_fake_cernere> \
//        --launcher <nexus-launcher> --runner <excubitor-session-runner> \
//        [--route tailnet|gate|gate-short] [--nginx <nginx>] [--only a,b] [--slow] [--keep] \
//        [--nexus-loop <nexus-loop>] [--nexus <nexus>] [--asker <concordia_thinking_asker>] [--nexus-loop-api <nexus-loop-local-api>] \
//        [--cli <concordia-cli>] [--cernere-build <cernere-server のフォルダ> --cernere-migrations <migrations>]
//
// 本物: 管制の Cc (concordia)、ワーカー用 Cc (concordia-worker)、起動役 (Nexus)、ランナー (Excubitor)。全部、別のプロセスで動かす。
// 偽物: Cernere (下の --cernere-build を渡した時を除く)、製品 (/bin/sh の短い仕事)、Claude Code の CLI と端末、提供元の通信の出口。同じ PC の 127.0.0.1 だけを使う。
// --route は、ワーカーから管制への道。tailnet (既定) は相互の証明書の wss。gate は公開の 443 の道で、TLS を終わらせる偽の入り口を間に置く。
// gate-short は、その入り口が WebSocket だけを通さない時 (要求 1 つずつの道だけで動く)。openssl の命令が要る。
// --nginx を渡すと、偽の入り口と管制の間に、本物の nginx と本番の設定のひな形 (native/deploy/worker-entrance.conf.in) を置く。
// 偽の入り口は、CloudFront のように、合言葉の見出しを付けて TLS でつなぎ直す。
// 公開の道のワーカーは、管制が出したトークンで名乗る。トークンは、Cernere でログインした管理者の Cookie で、画面と同じ口から出す。
// --cernere-build を渡すと、Cernere が本物 (C++ 版) になる (tests/e2e/cernere.mjs)。--route tailnet では使わない。root・Postgres・Redis が要る。
// --nexus-loop を渡すと、オートループの筋書きも動かす (公開の道だけ。C のコンパイラー cc が要る)。Actio と Claude Code は偽物、git と作業ツリーは本物。
// --asker も渡すと、考える仕事の筋書きも動かす。頼む機能はまだ無いので、本物の台帳のコードで同じ DB に頼む小さなプログラムが代わりをする。答えるのは偽の Claude Code。
// --nexus-loop-api も渡すと、組織の鍵の道も動かす。Nexus の試験のプログラムで、送り先だけが違う (この PC の偽の Messages API)。鍵は test- で始まる物だけ。
// 委託に替えた機能 (議論・デイリーゴール・ナレッジフロー・ナレッジ検索) の筋書きも、この道で動かす。機能は本物で、Discord・Slack・Notion・Actio が偽物 (products.mjs)。
// --launcher-api <nexus-launcher-local-api> を渡すと、クラウドのセッションを claude.ai のルーティンの API で始める筋書きも動かす。送り先だけが違う試験のプログラムで、API はこの PC の偽物。
// --session-task <excubitor-session-task> も渡すと、セッションの Claude 自身が答える筋書きも動かす。Claude のふりをするのは、フォルダを見て答えを書くこの試験。
// --kit <make-kit.sh が作ったフォルダ> も渡すと、クラウドに置く 1 組 (Excubitor の native/deploy/cloud-session) を、ルーティンと CLI の両方から始めて通す。
// --nexus を渡すと、ランナーが工程の終わりに本物の nexus を呼ぶところも見る。
// 筋書きごとに別の一式を立てて、同時に動かす。--slow は、5 分の期限切れを待つ筋書きも動かす。Linux だけ。
import { ask_worker, Entrance, listening } from './worker_fixture.mjs';
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { createHash, randomBytes, randomUUID } from 'node:crypto';
import { appendFileSync, chmodSync, copyFileSync, existsSync, readlinkSync, mkdirSync, mkdtempSync, openSync, readFileSync, readdirSync, realpathSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import net from 'node:net';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import tls from 'node:tls';
import { FakeCernere, RealCernere, free_port, kPublicHost } from './cernere.mjs';
import { Products } from './products.mjs';

const options = {};
for (let i = 2; i < process.argv.length; ++i) {
	const name = process.argv[i].replace(/^--/, '');
	options[name] = ['slow', 'keep'].includes(name) ? true : process.argv[++i];
}
for (const name of ['concordia', 'worker', 'launcher', 'runner', ...((options.route ?? 'tailnet') === 'tailnet' ? ['cernere'] : [])]) assert.ok(options[name], `--${name} が要る`);

const kRoute = options.route ?? 'tailnet';
assert.ok(['tailnet', 'gate', 'gate-short'].includes(kRoute));
const kGate = kRoute !== 'tailnet';

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const sha256 = (data) => createHash('sha256').update(data).digest('hex');
const kShell = realpathSync('/bin/sh');
const definition_of = (version) => sha256(`definition ${version}`);
const kWorker = 'concordia_worker_e2e';
const kSite = 'head-office';
const kHeavy = 'concordia_worker_heavy'; // 2 台目を使う筋書きだけが上げる
const kHeavySite = 'heavy-door';
const kCloudSite = 'cloud-door';
const kAttempt = { workflowRunId: 'run-e2e', nodeId: 'build', attempt: 2 };
const kAttemptEnv = ['CONCORDIA_WORKFLOW_RUN_ID=run-e2e', 'CONCORDIA_WORKFLOW_NODE_ID=build', 'CONCORDIA_WORKFLOW_ATTEMPT=2'];

async function until(what, check, ms = 40_000) {
	for (const end = Date.now() + ms; Date.now() < end; await sleep(100)) {
		const value = await check();
		if (value) return value;
	}
	throw new Error(`時間切れ: ${what}`);
}

async function call(port, method, path, { body, headers = {} } = {}) {
	const answer = await fetch(`http://127.0.0.1:${port}${path}`, {
		method, body: body === undefined ? undefined : JSON.stringify(body),
		headers: { ...(body === undefined ? {} : { 'content-type': 'application/json' }), ...headers },
	});
	const text = await answer.text();
	return { status: answer.status, body: text ? JSON.parse(text) : null };
}

// ブラウザのふり。Host と、画面から送った時だけ付く見出しを付ける
function browse(port, method, path, { body, headers = {} } = {}) {
	return new Promise((done, fail) => {
		const origin = method === 'GET' ? {} : { origin: `https://${kPublicHost}`, 'sec-fetch-site': 'same-origin', 'content-type': 'application/json' };
		http.request({ host: '127.0.0.1', port, method, path, headers: { host: kPublicHost, ...origin, ...headers } }, async (answer) => {
			const text = Buffer.concat(await answer.toArray()).toString();
			let read = text;
			try { read = JSON.parse(text); } catch { /* JSON でない断り */ }
			done({ status: answer.statusCode, body: read, cookie: answer.headers['set-cookie']?.[0]?.split(';')[0] });
		}).on('error', fail).end(body === undefined ? undefined : JSON.stringify(body));
	});
}

// HTTP の中継。drop に書いた口は、相手に届けてから、返事だけを捨てる。add は見出しを足す (提供元の通信の出口のふり)
class HttpDoor {
	constructor(target, add = {}) {
		this.target = target;
		this.add = add;
		this.drop = new Map();
		this.seen = [];
	}
	async open() {
		this.server = http.createServer((ask, reply) => {
			const chunks = [];
			ask.on('data', (chunk) => chunks.push(chunk)).on('end', () => {
				const headers = { ...ask.headers, ...this.add, host: `127.0.0.1:${this.target}` };
				const on = http.request({ host: '127.0.0.1', port: this.target, method: ask.method, path: ask.url, headers }, (answer) => {
					const back = [];
					answer.on('data', (chunk) => back.push(chunk)).on('end', () => {
						this.seen.push({ path: ask.url, status: answer.statusCode, body: Buffer.concat(back).toString() });
						const left = this.drop.get(ask.url) ?? 0;
						if (left > 0) {
							this.drop.set(ask.url, left - 1);
							ask.socket.destroy();
							return;
						}
						reply.writeHead(answer.statusCode, answer.headers).end(Buffer.concat(back));
					});
				});
				on.on('error', () => ask.socket.destroy());
				on.end(Buffer.concat(chunks));
			});
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		return this;
	}
	count(path) { return this.seen.filter((each) => each.path === path).length; }
	close() { this.server.closeAllConnections(); this.server.close(); }
}

// ワーカーの口の前に立つ中継 (Unix ソケット)。drop に書いた頼みは、ワーカーに届けてから、答えだけを捨てる
class LocalDoor {
	constructor(path, target) {
		this.path = path;
		this.target = target;
		this.drop = new Map();
		this.seen = [];
	}
	async open() {
		this.server = net.createServer((near) => {
			let asked = '';
			const far = net.connect(this.target);
			far.on('error', () => near.destroy());
			near.on('error', () => far.destroy());
			near.on('data', (part) => { asked += part; far.write(part); }).on('close', () => far.destroy());
			let answered = '';
			far.on('data', (part) => {
				answered += part;
				if (!answered.endsWith('\n')) return;
				const { call, body } = JSON.parse(asked);
				this.seen.push({ call, ...JSON.parse(answered) });
				const name = this.drop.has(call) || call !== 'think' ? call : `think ${JSON.parse(body).op}`;
				const left = this.drop.get(name) ?? 0;
				if (left > 0) this.drop.set(name, left - 1);
				else near.write(answered);
				near.end();
			}).on('close', () => near.end());
		}).listen(this.path);
		await new Promise((done) => this.server.once('listening', done));
		return this;
	}
	count(call) { return this.seen.filter((each) => each.call === call).length; }
	close() { this.server.close(); }
}


// ルーティンの API のふり。始めたセッションは「クラウドの中」で、受け取った文から番号を読み、置いてあるランナーを 1 回動かす。
// next に入れた順に、答え方を替える: 'lost' は、セッションを作ってから答えずに切る。数は、作らずにその番号で断る
class FakeRoutine {
	constructor(start) { this.start = start; this.next = []; this.asked = []; this.sessions = []; this.runners = []; }
	async open() {
		this.server = http.createServer((ask, reply) => {
			let body = '';
			ask.on('data', (part) => { body += part; }).on('end', () => {
				this.asked.push({ method: ask.method, path: ask.url, headers: ask.headers, body: JSON.parse(body) });
				const how = this.next.shift();
				if (typeof how === 'number') return reply.writeHead(how, { 'content-type': 'application/json', 'retry-after': '6' }).end('{"type":"error","error":{"type":"x","message":"x"}}');
				const id = `session_e2e${this.sessions.length + 1}`;
				this.sessions.push(id);
				this.start(JSON.parse(this.asked.at(-1).body.text), this.sessions.length);
				if (how === 'lost') return ask.socket.destroy();
				reply.writeHead(200, { 'content-type': 'application/json' }).end(JSON.stringify({ type: 'routine_fire', claude_code_session_id: id, claude_code_session_url: `https://claude.ai/code/${id}` }));
			});
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		return this;
	}
	close() {
		this.server.close();
		this.server.closeAllConnections();
		for (const runner of this.runners) runner.kill();
	}
}

// ワーカーと管制の間の回線。cut で全部を切り、つながらなくする
class Wire {
	constructor(target) { this.target = target; this.sockets = new Set(); this.up = true; }
	async open() {
		this.server = net.createServer((near) => {
			if (!this.up) return near.destroy();
			const far = net.connect(this.target, '127.0.0.1');
			for (const [socket, other] of [[near, far], [far, near]]) {
				this.sockets.add(socket);
				socket.on('error', () => {}).on('close', () => { this.sockets.delete(socket); other.destroy(); });
				socket.pipe(other);
			}
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		return this;
	}
	cut() { this.up = false; for (const socket of this.sockets) socket.destroy(); }
	mend() { this.up = true; }
	close() { this.cut(); this.server.close(); }
}

// CloudFront のふりの後ろ半分と、本物の nginx。見出しを 1 つ足して (来た物は上書き)、TLS で nginx へ渡す
class Front {
	constructor(dir, entrance, gate) { this.dir = dir; this.entrance = entrance; this.gate = gate; }
	async open() {
		this.origin = await free_port();
		this.secret = randomBytes(32).toString('hex');
		const file = (name) => join(this.dir, name);
		mkdirSync(file('nginx'));
		writeFileSync(file('nginx/secret'), `"${this.secret}" 1;\n`, { mode: 0o600 });
		const values = { LISTEN: `127.0.0.1:${this.origin}`, NAME: 'localhost', GATE: this.gate, CERT: file('entrance.pem'), KEY: file('entrance.key'), SECRET: file('nginx/secret'), ACME: file('nginx'), LOG: file('nginx/access.log') };
		const template = readFileSync(new URL('../../deploy/worker-entrance.conf.in', import.meta.url), 'utf8');
		writeFileSync(file('nginx/entrance.conf'), template.replace(/^#.*\n/gm, '').replace(/@([A-Z]+)@/g, (_, name) => { assert.ok(values[name], name); return values[name]; }));
		const temp = ['client_body', 'proxy', 'fastcgi', 'uwsgi', 'scgi'].map((name) => `${name}_temp_path ${file(`nginx/${name}`)};`).join(' ');
		writeFileSync(file('nginx/nginx.conf'), `daemon off; master_process off; pid ${file('nginx/pid')}; error_log ${file('nginx/error.log')}; events {} http { ${temp} include ${file('nginx/entrance.conf')}; }\n`);
		this.nginx = spawn(resolve(options.nginx), ['-c', file('nginx/nginx.conf'), '-e', file('nginx/error.log')], { cwd: this.dir, stdio: 'ignore' });
		const agent = new https.Agent({ keepAlive: true });
		const place = { host: '127.0.0.1', port: this.origin, servername: 'localhost', ca: readFileSync(this.entrance.ca), agent };
		const headers = (from) => ({ ...from.headers, 'x-origin-verify': this.secret });
		this.server = http.createServer((ask, answer) => {
			const far = https.request({ ...place, method: ask.method, path: ask.url, headers: headers(ask) }, (got) => { answer.writeHead(got.statusCode, got.headers); got.pipe(answer); });
			far.on('error', () => { if (answer.headersSent) answer.destroy(); else answer.writeHead(502, { 'content-type': 'text/html' }).end('<html>bad gateway</html>'); });
			ask.pipe(far);
		}).on('upgrade', (ask, near, head) => {
			const far = tls.connect({ host: place.host, port: place.port, servername: place.servername, ca: place.ca }, () => {
				far.write(`${ask.method} ${ask.url} HTTP/1.1\r\n${Object.entries(headers(ask)).map(([name, value]) => `${name}: ${value}\r\n`).join('')}\r\n`);
				far.write(head);
				near.pipe(far).pipe(near);
			});
			near.on('error', () => far.destroy()).on('close', () => far.destroy());
			far.on('error', () => near.destroy()).on('close', () => near.destroy());
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		await until('nginx が始まる', () => new Promise((done) => { const probe = net.connect(this.origin, '127.0.0.1', () => { probe.destroy(); done(true); }).on('error', () => done(false)); }));
		// CloudFront を通らない要求と、知らない道は、管制まで届かない
		const status = (path, more) => new Promise((done, fail) => { https.request({ ...place, agent: undefined, path, method: 'POST', headers: { host: 'localhost', ...more } }, (got) => { got.resume(); done(got.statusCode); }).on('error', fail).end('x'); });
		assert.equal(await status('/worker/call', {}), 403);
		assert.equal(await status('/worker/call', { 'x-origin-verify': 'wrong' }), 403);
		assert.equal(await status('/v1/health', { 'x-origin-verify': this.secret }), 404);
		return this;
	}
	close() { this.nginx?.kill('SIGKILL'); this.server?.closeAllConnections(); this.server?.close(); }
}

// Actio のふり。タスクは持ち主の物だけ。書き換えは、渡された欄をそのまま重ねる
class FakeActio {
	constructor(user) { this.user = user; this.tasks = new Map(); this.requests = 0; }
	add(title, description, createdAt) {
		const id = randomUUID();
		this.tasks.set(id, { id, title, description, projectId: 'p-1', ownerId: this.user, teamId: null, status: 'open', source: 'concordia.taskflow.v3', sourceRef: null, pluginId: 'concordia.taskflow.v3', pluginPayload: { version: 3 }, createdAt, priority: 'high', category: null });
		return this.tasks.get(id);
	}
	async open() {
		this.server = http.createServer(async (ask, reply) => {
			const body = Buffer.concat(await ask.toArray()).toString();
			this.requests += 1;
			const say = (status, value) => reply.writeHead(status, { 'content-type': 'application/json' }).end(JSON.stringify(value));
			if (ask.url === '/api/auth/me') return say(200, { id: this.user });
			if (ask.method === 'GET' && ask.url.startsWith('/api/tasks?')) return say(200, { tasks: [...this.tasks.values()], nextCursor: null });
			if (ask.method === 'POST' && ask.url === '/api/tasks') {
				const made = { ...this.add('', '', new Date().toISOString()), ...JSON.parse(body) };
				this.tasks.set(made.id, made);
				return say(200, { task: made });
			}
			const task = this.tasks.get(ask.url.replace('/api/tasks/', ''));
			if (!task) return say(404, {});
			if (ask.method === 'PATCH') Object.assign(task, JSON.parse(body));
			return say(200, { task });
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		this.url = `http://127.0.0.1:${this.port}`;
		return this;
	}
	close() { this.server.closeAllConnections(); this.server.close(); }
}

class World {
	constructor(name) {
		this.name = name;
		this.dir = mkdtempSync(join(tmpdir(), `run-loop-${name}-`));
		this.children = new Set();
		this.more = { control: {}, worker: {} }; // 足す設定
		this.doors = [];
		this.workflows = 0;
		mkdirSync(join(this.dir, 'db'));
		mkdirSync(join(this.dir, 'epoch'));
	}
	file(name) { return join(this.dir, name); }
	read(name) { return existsSync(this.file(name)) ? readFileSync(this.file(name), 'utf8') : ''; }
	// この一式のフォルダで動いている製品とその子 (ほかの筋書きの物は数えない)
	running(mark) {
		return readdirSync('/proc').filter((pid) => {
			try { return /^\d+$/.test(pid) && readlinkSync(`/proc/${pid}/cwd`) === this.dir && readFileSync(`/proc/${pid}/cmdline`, 'utf8').split('\0').includes(mark) && alive(pid); } catch { return false; }
		}).map(Number);
	}
	starts(key) { return this.read(`starts-${key}`).split('\n').filter(Boolean).length; }

	start(label, command, args, env, stdin = 'ignore') {
		const log = openSync(this.file(`${label}.log`), 'a');
		// 環境は渡した物だけ。この PC の鍵や設定を持ち込まない
		const child = spawn(command, args, { cwd: this.dir, stdio: [stdin, stdin === 'pipe' ? 'pipe' : log, log], env: { PATH: '/usr/bin:/bin', HOME: this.dir, LANG: 'C.UTF-8', ...env } });
		child.gone = new Promise((done) => child.once('exit', (code, signal) => { this.children.delete(child); done(code ?? signal); }));
		this.children.add(child);
		return child;
	}
	async stop(child, signal = 'SIGTERM') {
		child.kill(signal);
		const gone = await Promise.race([child.gone, sleep(15_000).then(() => 'late')]);
		if (gone === 'late') { child.kill('SIGKILL'); await child.gone; }
		return gone;
	}

	async open() {
		this.ports = {};
		for (const name of ['cernere', 'control', 'federation', 'workers']) this.ports[name] = await free_port();
		this.wire = kGate ? await new Entrance(this.dir, this.ports.workers, kRoute === 'gate').open() : await new Wire(this.ports.workers).open();
		this.doors.push(this.wire);
		if (kGate && options.nginx) {
			const front = new Front(this.dir, this.wire, this.ports.workers);
			this.doors.push(front);
			await front.open();
			this.wire.target = front.port;
		}
		if (kGate) {
			this.web_cernere = options['cernere-build'] ? new RealCernere(this.dir, { build: options['cernere-build'], migrations: options['cernere-migrations'] }) : new FakeCernere();
			await this.web_cernere.open();
			this.identity = () => ({});
		} else {
			const cernere = this.cernere = this.start('cernere', resolve(options.cernere), [String(this.ports.cernere), this.dir, kWorker], {}, 'pipe');
			const key = await new Promise((done, fail) => { cernere.stdout.once('data', (data) => done(String(data).trim())); cernere.gone.then(() => fail(new Error('偽の Cernere が始まらない'))); });
			this.identity = (role) => ({
				CONCORDIA_SERVICE_LINK_KEY: this.read(`${role}.pem`), CONCORDIA_CERNERE_CLIENT_ID: 'id', CONCORDIA_CERNERE_CLIENT_SECRET: 'secret',
				CONCORDIA_SERVICE_LINK_CERNERE_KEYS: key, CONCORDIA_SERVICE_LINK_CERNERE_URL: `wss://127.0.0.1:${this.ports.cernere}`,
			});
		}
		this.admin = randomBytes(24).toString('hex');
		this.secrets = { box: randomBytes(32).toString('base64'), run: randomBytes(32).toString('hex') };
		this.worker_tokens = {};
		await this.open_control();
		this.tokens = {};
		for (const site of [kSite, kCloudSite, kHeavySite]) {
			const made = await this.human('/v1/federation/sites', { site_id: site });
			assert.equal(made.status, 201, JSON.stringify(made.body));
			this.tokens[site] = made.body.token;
		}
		this.credentials = {};
		await this.add_target('head-office', 'worker', kWorker, kSite);
		await this.add_target('claude-cloud-a', 'claude-cloud', 'env-e2e', kCloudSite);
		if (kGate) {
			await this.sign_in();
			await this.issue(kWorker, [kSite]);
		}
		await this.open_worker();
		this.near = await new LocalDoor(this.file('near.sock'), this.file('worker.sock')).open(); // 起動役とランナーから、ワーカー用 Cc まで
		this.doors.push(this.near);
		await until('ワーカーが管制に届く', async () => (await ask_worker(this.file('worker.sock'), { call: 'reserved', site: kSite, token: this.tokens[kSite] })).status === 200);
		return this;
	}
	async open_control() {
		this.control = this.start('control', resolve(options.concordia), [], {
			CONCORDIA_MODE: 'org', CONCORDIA_PORT: String(this.ports.control), CONCORDIA_DB_PATH: this.file('db/cc.db'), CONCORDIA_DB_CREATE: '1',
			CONCORDIA_SECRET_KEY: this.secrets.box, CONCORDIA_ADMIN_TOKEN: this.admin, CONCORDIA_FEDERATION_LISTEN: '1', CONCORDIA_FEDERATION_LISTEN_PORT: String(this.ports.federation),
			...(kGate ? this.web_cernere.control_env() : { CONCORDIA_SERVICE_LINK: '1', CONCORDIA_SERVICE_LINK_TENANT: 'e2e' }), CONCORDIA_SESSION_RUNS: '1', CONCORDIA_SESSION_RUN_SECRET: this.secrets.run,
			CONCORDIA_SESSION_RUN_EPOCH_PATH: this.file('epoch/epoch.json'), ...this.identity('control'), ...this.more.control,
			...(kGate
				? { CONCORDIA_WORKER_GATE_URL: this.wire.url, CONCORDIA_WORKER_GATE_PORT: String(this.ports.workers) }
				: { CONCORDIA_WORKER_LISTEN: `127.0.0.1:${this.ports.workers}`, CONCORDIA_WORKERS: JSON.stringify([{ service: kWorker, sites: [kSite] }, { service: kHeavy, sites: [kHeavySite] }]) }),
		});
		await this.up(this.ports.control, this.control, '管制');
		assert.ok(listening(this.control.pid).length >= 3); // 数え方が効いていること: 管制は画面・連合・ワーカーの口を待つ
	}
	async open_worker() {
		this.worker = this.start('worker', resolve(options.worker), [], {
			CONCORDIA_WORKER_ENDPOINT: this.file('worker.sock'), CONCORDIA_WORKER_STATE_PATH: this.file('worker.db'), CONCORDIA_WORKER_EXCHANGE_CREDENTIAL: this.credentials['head-office'],
			...(kGate ? this.gate_env() : { CONCORDIA_WORKER_NAME: kWorker, CONCORDIA_WORKER_CONTROL_URL: `wss://127.0.0.1:${this.wire.port}`, ...this.identity('worker') }),
			...this.more.worker,
		});
		await this.ready(this.worker, 'ワーカー', async () => (await this.worker_status().catch(() => null))?.ok);
		// 子は Web の待受を持たない: TCP の待受が 1 つも無い
		assert.deepEqual(listening(this.worker.pid), []);
	}
	gate_env(name = kWorker) {
		return { CONCORDIA_WORKER_NAME: name, CONCORDIA_WORKER_CONTROL_URL: this.wire.url, CONCORDIA_WORKER_TOKEN: this.worker_tokens[name], SSL_CERT_FILE: this.wire.ca };
	}
	// ワーカーのプログラムで、つながるかだけを確かめる
	async check_worker(more = {}) {
		const child = this.start('check', resolve(options.worker), ['check'], { ...this.gate_env(), ...more }, 'pipe');
		let said = '';
		child.stdout.on('data', (data) => { said += data; });
		await new Promise((done) => child.once('close', done)); // 書いた物を読み終えてから
		return { code: await child.gone, said };
	}
	// 管理者が Cernere でログインして、管制の画面に入る
	async sign_in() {
		const entered = await browse(this.ports.control, 'GET', '/v1/admin/worker-tokens', { headers: { 'cf-access-jwt-assertion': await this.web_cernere.assertion() } });
		assert.equal(entered.status, 200, JSON.stringify(entered.body));
		assert.ok(entered.cookie);
		this.cookie = entered.cookie;
	}
	// 画面から送る。管理トークンは付けない
	screen(path, body, headers = {}) { return browse(this.ports.control, body === undefined ? 'GET' : 'POST', path, { body, headers: { cookie: this.cookie, ...headers } }); }
	async issue(worker, sites, { days = 30, loopSite, thinking } = {}) {
		const made = await this.screen('/v1/admin/worker-tokens', { worker, sites, days, ...(loopSite ? { loopSite } : {}), ...(thinking ? { thinking } : {}) });
		assert.equal(made.status, 200, JSON.stringify(made.body));
		return this.worker_tokens[worker] = made.body.token;
	}
	async listed(worker = kWorker) { return (await this.human_reads('/v1/admin/worker-tokens')).body.workers.find((row) => row.service === worker); }
	human_reads(path) { return call(this.ports.control, 'GET', path, { headers: { 'x-concordia-admin-token': this.admin } }); }
	// Cernere の管理者がすること
	async in_cernere(line) {
		const done = new Promise((ready) => this.cernere.stdout.once('data', ready));
		this.cernere.stdin.write(`${line}\n`);
		assert.equal(String(await done).trim(), 'done');
	}
	// 2 台目の環境。起動先 heavy と、その口 (heavy.sock)
	async open_heavy() {
		if (!this.credentials.heavy) {
			await this.add_target('heavy', 'worker', kHeavy, kHeavySite);
			if (kGate) await this.issue(kHeavy, [kHeavySite]);
			else await this.in_cernere(`worker ${kHeavy}`);
		}
		const socket = this.file('heavy.sock');
		if (!this.heavy_near) this.doors.push(this.heavy_near = await new LocalDoor(this.file('heavy-near.sock'), socket).open());
		this.heavy = this.start('heavy', resolve(options.worker), [], {
			CONCORDIA_WORKER_ENDPOINT: socket, CONCORDIA_WORKER_STATE_PATH: this.file('heavy.db'), CONCORDIA_WORKER_EXCHANGE_CREDENTIAL: this.credentials.heavy,
			...(kGate ? this.gate_env(kHeavy) : { CONCORDIA_WORKER_NAME: kHeavy, CONCORDIA_WORKER_CONTROL_URL: `wss://127.0.0.1:${this.wire.port}`, ...this.identity(kHeavy) }),
		});
		await this.ready(this.heavy, '2 台目のワーカー', async () => (await ask_worker(socket, { call: 'reserved', site: kHeavySite, token: this.tokens[kHeavySite] }).catch(() => null))?.status === 200);
	}
	heavy_launcher() {
		return this.launcher('launcher-heavy', { site: kHeavySite, cc: { worker_endpoint: this.heavy_near.path },
			targets: { heavy: { type: 'ex-runner', runner: resolve(options.runner), config: this.file('runner-heavy.json'), log_file: this.file('runner-heavy.log') } } });
	}
	async worker_status() { return (await ask_worker(this.file('worker.sock'), { call: 'status' })).body; }
	up(port, child, what) { return this.ready(child, what, async () => (await call(port, 'GET', '/health').catch(() => null))?.status === 200); }
	async ready(child, what, check) {
		let gone;
		child.gone.then((code) => { gone = code; });
		await until(`${what}が始まる`, async () => {
			if (gone !== undefined) throw new Error(`${what}が終わった (${gone}): ${this.dir}`);
			return check();
		});
	}
	human(path, body) { return call(this.ports.control, 'POST', path, { body, headers: { 'x-concordia-admin-token': this.admin } }); }
	async add_target(id, provider, environmentId, launcherSite, more = {}) {
		const made = await this.human('/v1/admin/session-runs/targets', { schemaVersion: 1, id, provider, environmentId, launcherSite, ...more });
		assert.equal(made.status, 200, JSON.stringify(made.body));
		this.credentials[id] = made.body.exchangeCredential;
		assert.equal((await this.human(`/v1/admin/session-runs/targets/${id}/state`, { verified: true })).status, 200);
	}

	// 製品。始まった数を 1 行ずつ残す。script の $1 は依頼の名前
	async product(operation, script, { timeLimitSec = 60, cleanupSec = 10, executable = kShell, version = '1', inputKeys = ['name'], targets = ['head-office', 'claude-cloud-a', ...(this.branches ? ['claude-branch'] : [])], filesDir, args, more = {}, textKeys, eligibility = {} } = {}) {
		this.products = (this.products ?? []).filter((each) => each.operation !== operation);
		this.products.push({ service: 'e2e', operation, profile: 'cpu', executable, args: args ?? ['-c', `echo "$$" >> starts-$1; env > env-$1; ${script}`, 'product', ...inputKeys.map((key) => `{input.${key}}`), ...(filesDir ? ['{filesDir}'] : [])], cwd: this.dir, describe: { place: 'e2e' }, ...(filesDir ? { filesDir } : {}), ...more, ...(options.nexus ? { harnessClose: { nexus: resolve(options.nexus), store: this.file('nexus-store') } } : {}) });
		const form = {
			schemaVersion: 1, id: `flow-${operation}`, name: operation, version, definitionHash: definition_of(version), contract: 'personal', ownerWork: true,
			limits: { maxConcurrent: 3, maxPerDay: 20, maxConsecutiveFailures: 5 },
			operations: [{
				service: 'e2e', operation, kind: 'one-shot', profiles: ['cpu'], targets, inputKeys, ...(textKeys ? { textKeys } : {}), timeLimitSec, cleanupSec, automatic: true, effects: [],
				requires: { executableSha256: sha256(readFileSync(executable)), place: 'e2e' },
				eligibility: { repositoryBytes: 1000, standardEnvironment: true, largeDependencyClone: false, heavyWork: false, needsLlm: false, capture: true, ...eligibility },
			}],
		};
		const made = await this.human('/v1/admin/session-runs/workflows', form);
		assert.equal(made.status, 200, JSON.stringify(made.body));
		for (const [file, where] of [['runner.json', { workerEndpoint: this.near.path }], ['runner-heavy.json', { workerEndpoint: this.file('heavy-near.sock') }], ['runner-cloud.json', this.egress && { ccUrl: `http://127.0.0.1:${this.egress.port}` }],
			...['one', 'two'].map((clone) => [`runner-branch-${clone}.json`, this.branches && { runBranch: { repository: this.file(`clone-${clone}`), reportSec: 5 } }])]) {
			if (where) writeFileSync(this.file(file), JSON.stringify({ ...where, logDir: this.file('product-logs'), products: this.products }));
		}
	}
	launcher(label = 'launcher', { site = kSite, cc = { worker_endpoint: this.near.path }, targets, results } = {}) {
		writeFileSync(this.file(`${label}.json`), JSON.stringify({
			cc: { ...cc, site_id: site, token_env: 'E2E_SITE_TOKEN' }, poll_sec: 1, ...(results ? { results } : {}),
			targets: targets ?? { 'head-office': { type: 'ex-runner', runner: resolve(options.runner), config: this.file('runner.json'), log_file: this.file('runner.log') } },
		}));
		return this.start(label, resolve(options.launcher), ['--config', this.file(`${label}.json`)], { E2E_SITE_TOKEN: this.tokens[site] });
	}
	// 結果を GitHub の枝で戻す起動先。GitHub の代わりに、この一式のフォルダの中の bare のリポジトリを使う。
	// 「クラウドの中」は clone-one。そこからは、ワーカーの口も管制も見えない (設定に書いていない)
	async open_branches(cli = '') {
		this.branches = this.file('github.git');
		execFileSync('git', ['init', '--quiet', '--bare', this.branches]);
		for (const clone of ['one', 'two']) execFileSync('git', ['clone', '--quiet', this.branches, this.file(`clone-${clone}`)], { stdio: 'ignore' });
		await this.add_target('claude-branch', 'claude-cloud', 'env-branch', kSite, { relayWorker: kWorker });
		this.more.worker.CONCORDIA_WORKER_TARGET_CREDENTIALS = `claude-branch=${this.credentials['claude-branch']}`;
		await this.stop(this.worker);
		await this.open_worker();
		const run = (clone) => `printf '{"schemaVersion":1,"attemptId":"%s","ledgerEpoch":"%s","service":"e2e","operation":"ok","profile":"cpu","target":"claude-branch"}\\n' "$2" "$3" | setsid ${resolve(options.runner)} --config ${this.file(`runner-branch-${clone}.json`)} > /dev/null 2>> cloud-${clone}.log`;
		writeFileSync(this.file('claude'), `#!/bin/sh\nset -- $2\n${run('one')} &\n${cli === 'twice' ? `sleep 3; ${run('two')} &\n` : ''}wait\n`);
		writeFileSync(this.file('terminal'), '#!/bin/sh\necho opened >> windows\nexec "$@"\n');
		chmodSync(this.file('terminal'), 0o755);
	}
	branch_launcher(label = 'launcher') {
		return this.launcher(label, {
			results: { repository: 'ludiars/runs', remote: this.branches, work_dir: this.file('nexus-runs'), visibility: 'public', poll_sec: 1 },
			targets: { 'claude-branch': { type: 'claude-cli', mode: 'window', command: kShell, args: [this.file('claude'), '--cloud', 'run {attemptId} {ledgerEpoch}'], cwd: this.dir, terminal: [this.file('terminal')] } },
		});
	}
	// 同じ起動先を、ルーティンの API で始める。端末の窓も claude の実行ファイルも要らない
	async routine_launcher(...next) {
		const start = ({ contract, attemptId, ledgerEpoch, ...rest }, count) => {
			assert.deepEqual([contract, rest], ['cc-routine-fire/1', {}]);
			const child = spawn(resolve(options.runner), ['--config', this.file(`runner-branch-${count % 2 ? 'one' : 'two'}.json`)], { cwd: this.dir, detached: true, stdio: ['pipe', 'ignore', openSync(this.file(`cloud-${count % 2 ? 'one' : 'two'}.log`), 'a')] });
			this.routine.runners.push(child);
			child.stdin.end(`${JSON.stringify({ schemaVersion: 1, attemptId, ledgerEpoch, service: 'e2e', operation: 'ok', profile: 'cpu', target: 'claude-branch' })}\n`);
		};
		this.routine = await new FakeRoutine(start).open();
		this.routine.next = next;
		this.doors.push(this.routine);
		writeFileSync(this.file('launcher.json'), JSON.stringify({
			cc: { worker_endpoint: this.near.path, site_id: kSite, token_env: 'E2E_SITE_TOKEN' }, poll_sec: 1,
			results: { repository: 'ludiars/runs', remote: this.branches, work_dir: this.file('nexus-runs'), visibility: 'public', poll_sec: 1 },
			targets: { 'claude-branch': { type: 'claude-routine', routine: 'trig_e2e', token_env: 'E2E_ROUTINE_TOKEN' } },
		}));
		return this.start('launcher', resolve(options['launcher-api']), ['--config', this.file('launcher.json')], { E2E_SITE_TOKEN: this.tokens[kSite], E2E_ROUTINE_TOKEN: 'test-routine-token', NEXUS_TEST_API_PORT: String(this.routine.port) });
	}
	// クラウドに置く 1 組を「結果のリポジトリ」に置き、登録も 1 組の物を使う。クラウドのセッションのふりは、新しい clone の中で steps.md のとおりにする sh
	async open_kit() {
		await this.open_branches();
		const kit = resolve(options.kit);
		const home = this.file('kit-home');
		execFileSync('git', ['clone', '--quiet', this.branches, home], { stdio: 'ignore' });
		execFileSync('cp', ['-r', join(kit, 'cc-run'), home]);
		const git = (...args) => execFileSync('git', ['-C', home, '-c', 'user.name=e2e', '-c', 'user.email=e2e@localhost', ...args], { stdio: 'ignore' });
		git('checkout', '--quiet', '-b', 'main');
		git('add', '-A');
		git('commit', '--quiet', '-m', 'kit');
		git('push', '--quiet', 'origin', 'main');
		execFileSync('git', ['-C', this.branches, 'symbolic-ref', 'HEAD', 'refs/heads/main']);
		this.kit_form = JSON.parse(readFileSync(join(kit, 'register', 'workflow.json'), 'utf8'));
		assert.equal((await this.human('/v1/admin/session-runs/workflows', this.kit_form)).status, 200);
		writeFileSync(this.file('claude'), `#!/bin/sh
echo called >> cli-calls
[ "$1" = --cloud ] && shift
attempt=$(printf %s "$1" | grep -oE 'e[0-9]+-[0-9a-f]+[.][A-Za-z0-9_-]+' | head -1)
session=$(mktemp -d ./session-XXXXXX)
git clone --quiet ${this.branches} "$session/repo" 2>/dev/null
export CC_RUN_HOME="$PWD/$session/cc-run"
bash "$session/repo/cc-run/run.sh" "$attempt" "\${attempt%%.*}" 2>> cloud-kit.log &
runner=$!
until [ -f "$CC_RUN_HOME/task/task.md" ]; do kill -0 $runner 2>/dev/null || exit 1; sleep 0.2; done
( cd "$CC_RUN_HOME/task"; sed 's/^/> /' task.md; [ ! -f context.md ] || cat context.md previous/answer.md ) > "$CC_RUN_HOME/task/answer/answer.md"
printf ok > "$CC_RUN_HOME/task/done"
wait $runner
echo "ended $?" >> cloud-kit.log
bash "$session/repo/cc-run/run.sh" "$attempt" "\${attempt%%.*}" 2>> cloud-kit.log
echo "again $?" >> cloud-kit.log
`);
	}
	answer(id) { return call(this.ports.control, 'GET', `/v1/admin/session-runs/requests/${id}/answer`); }
	// 1 件目の答えを、2 件目へ場所で渡す
	async run_kit() {
		this.epoch ??= (await call(this.ports.control, 'GET', '/v1/session-runs/ledger')).body.ledgerEpoch;
		const { id, version, definitionHash, operations: [{ service, operation, targets: [target] }] } = this.kit_form;
		const ask = async (name, input, text) => {
			const made = await call(this.ports.control, 'POST', '/v1/session-runs', { body: { schemaVersion: 1, idempotencyKey: name, ledgerEpoch: this.epoch, requester: 'owner', workflow: { id, version, definitionHash }, service, operation, profile: 'cpu', target, input } });
			assert.equal(made.body.run?.state, 'reserved', JSON.stringify(made.body));
			const ended = await this.reach(made.body.run.requestId, ['succeeded', 'failed', 'unknown', 'expired'], 60_000);
			assert.equal(ended.state, 'succeeded', JSON.stringify(ended));
			assert.equal(this.git('show', `${ended.evidence.files.commit}:answer.md`), text);
			// Cc だけでも読める
			assert.equal(ended.answer.state, 'kept');
			assert.equal((await this.answer(made.body.run.requestId)).body.answer.text, text);
			return `${ended.evidence.repository} ${ended.evidence.files.ref} ${ended.evidence.files.commit}`;
		};
		const previous = await ask('one', { task: '1 行目\n2 行目\n', previous: '' }, '> 1 行目\n> 2 行目\n');
		await until('同じ機械では 2 度目を断る', () => this.read('cloud-kit.log').includes('again '));
		assert.match(this.read('cloud-kit.log'), /ended 0\n[^]*again 6\n/);
		await ask('two', { task: '次\n', item: 'PR-7', previous }, '> 次\n対象: PR-7\n前の段の答え: previous/answer.md\n> 1 行目\n> 2 行目\n');
		assert.deepEqual(this.read('cli-calls').trim().split('\n'), ['called', 'called']);
	}
	// オートループの一式: 偽の Actio、偽の Claude Code、本物の git のリポジトリ、持ち主の設定。管制の旗とワーカーのトークンは、呼ぶ側が決める
	async open_loop({ loopSite = kSite, flags = true, mine = true } = {}) {
		this.owner = this.web_cernere.alice ?? this.web_cernere.user.userId;
		this.more.control = { CONCORDIA_NEXUS_OWNERS: `${kSite}=${this.owner}`, ...(flags ? { CONCORDIA_NEXUS_LOOP: '1', CONCORDIA_NEXUS_SETTINGS: '1' } : {}) };
		await this.restart_control();
		if (loopSite) {
			assert.equal((await this.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {})).status, 200);
			await this.issue(kWorker, [kSite], { loopSite });
		}
		await this.open_worker();
		this.actio = await new FakeActio(this.owner).open();
		this.doors.push(this.actio);
		for (const name of ['repo', 'loop-store', 'loop-work']) mkdirSync(this.file(name));
		const git = (...args) => execFileSync('git', ['-C', this.file('repo'), ...args], { stdio: 'ignore' });
		git('init', '--quiet', '-b', 'main');
		for (const [key, value] of [['user.name', 'e2e'], ['user.email', 'e2e@example.invalid'], ['commit.gpgsign', 'false']]) git('config', key, value);
		git('commit', '--quiet', '--allow-empty', '-m', 'first');
		this.fake_claude('claude-loop', `
case " $* " in
*" --tools= "*) cat > /dev/null; echo judged >> '${this.file('judged')}'; echo '{"result":"{\\"needs_human\\":\\"no\\",\\"scope\\":\\"none\\",\\"reason\\":\\"手元の変更だけ\\"}","is_error":false}';;
*) cat >> '${this.file('worked')}'; echo >> '${this.file('worked')}'; echo done >> made.txt; git add made.txt && git commit --quiet -m made && sleep 2 && echo '{"result":"直した","is_error":false}';;
esac
`);
		writeFileSync(this.file('owner.json'), JSON.stringify({ version: 1, owner_id: this.owner, auto_loop: { enabled: mine, projects: ['Cc'], limit: 1 } }), { mode: 0o600 });
	}
	nexus_loop(enabled = true) {
		writeFileSync(this.file('loop.json'), JSON.stringify({
			worker_endpoint: this.file('worker.sock'), store_dir: this.file('loop-store'), owner_settings: this.file('owner.json'),
			loop: { enabled, card_owner: this.owner, actio: { url: this.actio.url, projects: [{ code: 'Cc', actio_project: 'p-1', folder: this.file('repo'), base: 'main' }] }, runs: { work_dir: this.file('loop-work'), claude: this.file('claude-loop'), timeout_min: 1 } },
		}));
		return this.start('nexus-loop', resolve(options['nexus-loop']), ['--config', this.file('loop.json')], {});
	}
	// 実行形式の偽の Claude Code。Nexus は、実行形式でない物を起動しないので、書き付けを読む小さな実行形式にする
	fake_claude(name, script) {
		writeFileSync(this.file(`${name}.sh`), script);
		execFileSync('cc', ['-x', 'c', '-', '-o', this.file(name)], { input: `#include <unistd.h>\n#include <stdlib.h>\nint main(int n, char** v) { char** out = calloc(n + 2, sizeof *out); out[0] = "sh"; out[1] = ${JSON.stringify(this.file(`${name}.sh`))}; for (int i = 1; i < n; ++i) out[i + 1] = v[i]; execv("/bin/sh", out); return 127; }\n` });
	}
	async restart_control() {
		await this.stop(this.worker);
		await this.stop(this.control);
		await this.open_control();
		await this.sign_in();
	}
	async trust(how) {
		if (await this.listed()) assert.equal((await this.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {})).status, 200);
		await this.stop(this.worker);
		await this.issue(kWorker, [kSite], how);
		await this.open_worker();
		await until('ワーカーが管制に届く', async () => (await ask_worker(this.file('worker.sock'), { call: 'reserved', site: kSite, token: this.tokens[kSite] })).status === 200);
	}
	// 組織の月の上限を決める。決めるまでは、考える仕事を受け渡さない
	async allow_spending() {
		const limit = await call(this.ports.control, 'PUT', '/v1/admin/budgets/org/anthropic', { headers: { 'x-concordia-admin-token': this.admin }, body: { day: { usd: null, turns: null }, month: { usd: 50, turns: null }, reserve_usd: 0, reason: 'e2e' } });
		assert.equal(limit.status, 200, JSON.stringify(limit.body));
	}
	// 考える仕事の一式。偽の Claude Code は、頼みの「N 秒」だけ待ってから答える
	async open_thinking({ flag = true, thinking = true } = {}) {
		this.more.control = { CONCORDIA_DELEGATED_THINKING: '1' };
		await this.restart_control();
		await this.allow_spending();
		if (!flag) { this.more.control = {}; await this.restart_control(); }
		await this.trust({ thinking });
		mkdirSync(this.file('think-store'));
		const answer = (more) => `{"type":"assistant","message":{"model":"claude-e2e-1","content":[]}}\n{"type":"result","subtype":"success","is_error":false,"stop_reason":"end_turn","usage":{"input_tokens":10,"output_tokens":2},${more}}\n`;
		this.fake_claude('claude-think', `
if [ "$*" = -p ]; then exit 0; fi
cat > "${this.file('asked')}.$$"
echo $$ >> '${this.file('thought')}'
sleep "$(sed -n 's/.*答えるまで \\([0-9]*\\) 秒.*/\\1/p' "${this.file('asked')}.$$" | grep . || echo 0)"
case " $* " in
*" --json-schema "*) printf '${answer('"structured_output":{"ok":true}')}';;
*) printf '${answer('"result":"偽の答え"')}';;
esac
`);
		this.asker = this.start('asker', resolve(options.asker), [this.file('db/cc.db')], {}, 'pipe');
		this.asker.stdout.setEncoding('utf8');
	}
	// 頼む機能のふり。まだなら null
	async ask(key, prompt, more = {}) {
		const said = new Promise((done) => {
			let text = '';
			const take = (part) => { text += part; if (text.endsWith('\n')) { this.asker.stdout.off('data', take); done(text); } };
			this.asker.stdout.on('data', take);
		});
		this.asker.stdin.write(`${JSON.stringify({ key, prompt, ...more })}\n`);
		return JSON.parse(await said);
	}
	answered(key, prompt, more, ms = 40_000) { return until(`${key} の答えが機能に届く`, () => this.ask(key, prompt, more), ms); }
	works() {
		const db = new DatabaseSync(this.file('db/cc.db'), { readOnly: true });
		try { return Object.fromEntries(db.prepare('SELECT work_key, state, worker, model, usage, input, reply, reason FROM thinking_works ORDER BY created_at').all().map((row) => [row.work_key, { ...row }])); } finally { db.close(); }
	}
	works_of(feature) { return this.rows(`SELECT work_key, state, read_kind, worker, reason FROM thinking_works WHERE feature='${feature}'`); }
	nexus_think(enabled = true) {
		writeFileSync(this.file('think.json'), JSON.stringify({ worker_endpoint: this.near.path, store_dir: this.file('think-store'), think: { enabled, contract: 'subscription', claude: this.file('claude-think'), parallel: 1 } }));
		return this.start('nexus-think', resolve(options['nexus-loop']), ['--config', this.file('think.json')], {});
	}
	// 組織の鍵の道。偽の Messages API は、頼みの文を見て答えを変える
	async nexus_think_api(think) {
		this.api = { calls: [], hold: null };
		const usage = { input_tokens: 10, output_tokens: 2 };
		const said = (content, stop_reason = 'end_turn', more = {}) => [200, { type: 'message', role: 'assistant', model: 'claude-e2e-api-1', content, stop_reason, usage: { ...usage, ...more } }];
		const text = (value) => [{ type: 'text', text: value }];
		const reply = (body) => {
			const asked = body.messages[0].content.at(-1).text;
			if (think) return think({ asked, body, said, text });
			if (asked.includes('断る問い')) return said([], 'refusal');
			if (asked.includes('鍵が違う')) return [401, { type: 'error', error: { type: 'authentication_error', message: 'x' } }];
			if (asked.includes('調べもの') && body.messages.length === 1) {
				return said([{ type: 'server_tool_use', id: 's1', name: 'web_fetch', input: { url: 'https://a.example/' } }, { type: 'web_fetch_tool_result', tool_use_id: 's1',
					content: { type: 'web_fetch_result', url: 'https://a.example/', content: { type: 'document', title: '題', source: { type: 'text', media_type: 'text/plain', data: '読んだ本文' } } } }], 'pause_turn', { server_tool_use: { web_fetch_requests: 1 } });
			}
			return said(text(body.output_config.format ? '{"ok":true}' : '組織の答え'));
		};
		this.api.server = http.createServer(async (ask, answer) => {
			const body = JSON.parse(Buffer.concat(await ask.toArray()).toString());
			this.api.calls.push({ path: ask.url, key: ask.headers['x-api-key'], beta: ask.headers['anthropic-beta'], body });
			const [status, out] = reply(body);
			answer.writeHead(status, { 'content-type': 'application/json' }).end(JSON.stringify(out));
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.api.server.once('listening', done));
		this.doors.push({ close: () => { this.api.server.closeAllConnections(); this.api.server.close(); } });
		writeFileSync(this.file('think.json'), JSON.stringify({ worker_endpoint: this.near.path, store_dir: this.file('think-store'), think: { enabled: true, contract: 'org-key', key_env: 'THINK_KEY', parallel: 1 } }));
		return this.start('nexus-think', resolve(options['nexus-loop-api']), ['--config', this.file('think.json')], { THINK_KEY: 'test-secret-key', NEXUS_TEST_API_PORT: String(this.api.server.address().port), LUDIARS_ONESHOT_MODEL_SONNET: 'claude-e2e-api-1' });
	}
	// 委託に替えた機能の一式: 偽の Discord・Slack・Notion・Actio、作業コピー、予算の上限。seed は、表ができた後に入れる物
	async open_features(flags, seed) {
		this.actio = await new FakeActio('u-e2e').open();
		this.products = await new Products({ actio: this.actio, channels: kPlaces.map((place) => ({ ...place })), pages: kPages }).open();
		this.doors.push(this.actio, this.products);
		mkdirSync(this.file('repo'));
		mkdirSync(this.file('think-store'));
		execFileSync('git', ['-C', this.file('repo'), 'init', '--quiet', '-b', 'main']);
		execFileSync('git', ['-C', this.file('repo'), '-c', 'user.name=e2e', '-c', 'user.email=e2e@example.invalid', 'commit', '--quiet', '--allow-empty', '-m', 'タイトル画面を足した']);
		this.more.control = {
			CONCORDIA_DELEGATED_THINKING: '1', ...this.products.control_env(), ...flags, E2E_ACTIO_TOKEN: 'actio-e2e',
			CONCORDIA_ACTIO_TASK_BINDINGS: JSON.stringify([{ repoPath: this.file('repo'), project: 'Concordia', projectId: 'p-1', ownerId: 'u-e2e', authMode: 'bearer', tokenEnv: 'E2E_ACTIO_TOKEN' }]),
		};
		this.more.worker = { CONCORDIA_WORKER_GIT_ROOTS: this.dir, CC_NOTION_TOKEN_TEAM_DISCUSSION: 'ntn-discussion', CC_NOTION_TOKEN_KNOWLEDGE_FLOW: 'ntn-knowledge', CONCORDIA_WORKER_NOTION_API_BASE: this.products.url };
		await this.restart_control();
		await this.stop(this.control);
		this.sql([`INSERT INTO project_codes(code,project,repo_path,repo_origin,added_by,created_at,updated_at) VALUES ('Cc','Concordia','${this.file('repo')}',NULL,'e2e',1,1)`, ...seed]);
		await this.open_control();
		await this.sign_in();
		await this.allow_spending();
		await this.trust({ thinking: true });
	}
	sql(lines) {
		const db = new DatabaseSync(this.file('db/cc.db'));
		try { for (const line of lines) db.exec(line); } finally { db.close(); }
	}
	rows(query) {
		const db = new DatabaseSync(this.file('db/cc.db'), { readOnly: true });
		try { return db.prepare(query).all().map((row) => ({ ...row })); } finally { db.close(); }
	}
	written(to, op) { return this.products.writes.filter((each) => each.to === to && (!op || each.op === op)); }
	lines(name) { return this.read(name).split('\n').filter(Boolean).length; }
	// 何も始まっていない: Actio を読まず、点検の AI も、走行も、作業ツリーも無い
	nothing_started() {
		assert.deepEqual([this.actio.requests, this.lines('judged'), this.lines('worked'), readdirSync(this.file('loop-work'))], [0, 0, 0, []]);
	}
	git(...args) { return execFileSync('git', ['-C', this.branches, ...args], { encoding: 'utf8' }); }
	async order(name, operation, target = 'head-office', { version = '1', input = {}, attempt } = {}) {
		if (attempt) { // 試行の番号は、外からの本文では付けられない。運営エンジンの代わりに、入る行へ付ける
			const db = new DatabaseSync(this.file('db/cc.db'));
			db.exec(`CREATE TRIGGER attempt_${name} AFTER INSERT ON session_run_requests WHEN NEW.idempotency_key='${name}' BEGIN UPDATE session_run_requests SET workflow_attempt='${JSON.stringify(attempt)}' WHERE request_id=NEW.request_id; END`);
			db.close();
		}
		this.epoch ??= (await call(this.ports.control, 'GET', '/v1/session-runs/ledger')).body.ledgerEpoch;
		const made = await call(this.ports.control, 'POST', '/v1/session-runs', {
			body: { schemaVersion: 1, idempotencyKey: name, ledgerEpoch: this.epoch, requester: 'owner', workflow: { id: `flow-${operation}`, version, definitionHash: definition_of(version) }, service: 'e2e', operation, profile: 'cpu', target, input: { name, ...input } },
		});
		assert.equal(made.status, 200, JSON.stringify(made.body));
		return made.body;
	}
	async run(id) { return (await call(this.ports.control, 'GET', `/v1/session-runs/requests/${id}`)).body.run; }
	async reach(id, states, ms) {
		let last;
		try {
			return await until(states, async () => { last = await this.run(id); return [states].flat().includes(last?.state) && last; }, ms);
		} catch { throw new Error(`${states} にならない。今は ${JSON.stringify(last)}`); }
	}

	// 運営エンジンを、画面で作るワークフローと登録した仕事の段を開いて上げ直す。旗は設定のファイルで入れる (既定は切)。
	// ログインした管理者を、仕事の持ち主にする。役割もその人だけに渡す
	async open_ana(jobs, { roles = ['operator', 'workflow-editor', 'workflow-publisher', 'reviewer'] } = {}) {
		const person = this.web_cernere.user_id();
		jobs ??= { projects: ['demo'], unattended: true, owner: person };
		writeFileSync(this.file('ana.json'), JSON.stringify({ publicHost: true, roles: [{ person, roles, projects: ['demo'] }], providers: { sessionRuns: jobs }, workflows: { projects: ['demo'] } }));
		Object.assign(this.more.control, { CONCORDIA_ANA: '1', CONCORDIA_ANA_TENANT: 'e2e', CONCORDIA_ANA_DB_PATH: this.file('db/ana.db'), CONCORDIA_ANA_CONFIG: this.file('ana.json') });
		await this.stop(this.control);
		await this.open_control();
	}
	ana(path, body) { return this.screen(`/v1/ana/${path}`, body); }
	// 段は、登録から選んだ値で組む。bend は、わざと登録と違える所
	async save(title, steps, { texts, target = 'head-office' } = {}) {
		const parts = await this.ana('workflows/parts?project=demo');
		assert.equal(parts.status, 200, JSON.stringify(parts.body));
		const presets = parts.body.presets['session-run.start'].map((each) => each.with).filter((each) => each.target === target);
		const job = (id, operation, next, bend = {}) => ({
			id, summary: id, ask: 'session-run.start', version: '1.1.0', maxVisits: 2, result: { finished: next, failed: 'stopped', cancelled: 'stopped', timed_out: 'stopped' },
			with: { ...Object.fromEntries(Object.entries({ ...presets.find((each) => each.operation === operation), ...bend }).map(([name, value]) => [name, { const: value }])), item: { input: 'item' } },
		});
		const states = steps(job);
		const definition = {
			inputs: { item: { type: 'id', required: true } }, initial: states[0].id, criteria: [], ...(texts ? { texts } : {}),
			states: [...states, { id: 'look', summary: '出来を見る', maxVisits: 2, decision: { role: 'reviewer', command: 'この出来でよい', reason: '人が見て確かめる', expiresMs: 86400000 }, result: { approved: 'done', denied: states[0].id, expired: 'stopped' } },
				{ id: 'done', summary: '終わった', end: 'completed' }, { id: 'stopped', summary: '止めた', end: 'cancelled' }],
		};
		const saved = await this.ana('workflows', { project: 'demo', group: 'e2e', title, definition });
		assert.equal(saved.status, 200, JSON.stringify(saved.body));
		return { uid: saved.body.workflow.uid, digest: saved.body.version.digest };
	}
	async author(title, steps, more) {
		const flow = await this.save(title, steps, more);
		const active = await this.ana(`workflows/${flow.uid}/activate`, { rev: 1, digest: flow.digest });
		assert.equal(active.status, 200, JSON.stringify(active.body));
		return flow;
	}
	begin(flow, more) { return this.ana('runs', { project: 'demo', flow: flow.uid, flowDigest: flow.digest, title: 't', ...more }); }
	waits(run, before) { return until('人の判断を待つ', async () => (await this.ana('decisions')).body.decisions?.find((each) => each.run === run && each.id !== before), 90_000); }
	async decide(decision, choice) {
		const said = await this.ana(`decisions/${decision.id}`, { rev: decision.rev, choice });
		assert.equal(said.status, 200, JSON.stringify(said.body));
	}

	async close(failed) {
		for (const child of [...this.children].reverse()) await this.stop(child);
		for (const door of this.doors) door.close();
		await this.web_cernere?.close();
		if (!failed && !options.keep) rmSync(this.dir, { recursive: true, force: true });
	}
}

const alive = (pid) => { try { return !/^State:\s+Z/m.test(readFileSync(`/proc/${pid}/status`, 'utf8')); } catch { return false; } };
const scenarios = {
	async normal(w) {
		if (options.nexus) mkdirSync(w.file('nexus-store'));
		await w.product('ok', 'sleep 1; exit 0');
		await w.product('bad', 'exit 7');
		w.launcher();
		const { run } = await w.order('one', 'ok');
		const done = await w.reach(run.requestId, ['succeeded', 'failed', 'unknown']);
		assert.equal(done.state, 'succeeded');
		assert.equal(w.starts('one'), 1);
		const again = await w.order('one', 'ok'); // 同じ依頼の送り直し
		assert.ok(again.duplicate);
		assert.equal(again.run.requestId, run.requestId);
		const bad = await w.order('two', 'bad', 'head-office', { attempt: kAttempt });
		assert.equal((await w.reach(bad.run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'failed');
		for (const line of kAttemptEnv) assert.ok(w.read('env-two').split('\n').includes(line)); // 判定の記録に付ける番号が、製品まで届く
		assert.ok(!w.read('env-one').includes('CONCORDIA_'));
		if (options.nexus) { // 工程の仕事だけ、判定の記録がそろったと Nexus に残る
			const db = new DatabaseSync(w.file('nexus-store/nexus.db'), { readOnly: true });
			const kept = db.prepare('SELECT run_id, node_id, attempt, state FROM cc_harness_attempts').all().map((row) => ({ ...row }));
			db.close();
			assert.deepEqual(kept, [{ run_id: kAttempt.workflowRunId, node_id: kAttempt.nodeId, attempt: kAttempt.attempt, state: 'closing' }]);
		}
		await sleep(2500);
		assert.equal(w.starts('one'), 1);
		assert.equal(w.starts('two'), 1);
		// 秘密は、製品の環境にも、ログにも、ワーカーの控えにも出ない
		const key = JSON.parse(w.near.seen.find((each) => each.call === 'claim').body).key;
		assert.ok(key);
		const written = ['env-one', 'launcher.log', 'runner.log', 'control.log', 'worker.log'].map((name) => w.read(name)).join('\n') + readFileSync(w.file('worker.db'), 'latin1');
		const secrets = [key, w.tokens[kSite], w.credentials['head-office'], w.secrets.run, w.admin];
		if (kGate) secrets.push(w.worker_tokens[kWorker]);
		for (const secret of secrets) assert.ok(!written.includes(secret));
		if (kGate) assert.equal((await w.worker_status()).control.route, kRoute === 'gate' ? 'wss' : 'https');
		return '依頼 → 台帳 → ワーカー → 起動役 → ランナー → 製品 → 結果。失敗した仕事は failed。同じ依頼の送り直しでは動かない';
	},
	async state(w) {
		await w.product('ok', 'sleep 1; exit 0');
		w.launcher();
		const say = (call, body) => ask_worker(w.file('worker.sock'), { call, body: JSON.stringify(body) });
		const declare = (models, seconds = 600) => say('declare', {
			schemaVersion: 1, observedAt: new Date().toISOString(), expiresAt: new Date(Date.now() + seconds * 1000).toISOString(), settingsVersion: 's1',
			capabilities: models.map((model) => ({ provider: 'claude', model, version: '1', operations: ['run'], efforts: ['high'], available: true, reason: null })),
		});
		// 管制の写し。対象 → 本文
		const mirror = () => {
			if (!existsSync(w.file('db/mirror.db'))) return {};
			const db = new DatabaseSync(w.file('db/mirror.db'), { readOnly: true });
			try { return Object.fromEntries(db.prepare('SELECT subject, body FROM state_mirror_items WHERE removed_at IS NULL').all().map((row) => [row.subject, JSON.parse(row.body)])); } catch { return {}; } finally { db.close(); }
		};
		const models = () => Object.entries(mirror()).filter(([subject]) => subject.startsWith('capability/')).map(([, body]) => body.model).sort().join();
		assert.equal((await declare(['m1'])).status, 200);
		await sleep(6000);
		assert.ok(!existsSync(w.file('db/mirror.db'))); // 既定は切
		w.more = { control: { CONCORDIA_STATE_MIRROR_DB_PATH: w.file('db/mirror.db') }, worker: { CONCORDIA_WORKER_STATE: '1' } };
		await w.stop(w.worker);
		await w.stop(w.control);
		await w.open_control();
		await w.open_worker();
		await declare(['m1', 'm2']);
		await sleep(6000);
		if (!kGate) {
			assert.deepEqual(mirror(), {}); // Cernere で権限が付くまで、写しには何も入らない
			await w.in_cernere(`grant ${kWorker} session-run:relay state:put harness:put`);
		}
		await until('様子と能力が写しに出る', () => models() === 'm1,m2', 90_000);
		assert.equal(mirror()[`worker/${kWorker}`].route, { tailnet: 'tailnet', gate: 'wss', 'gate-short': 'https' }[kRoute]);
		// 仕事の道は、状態の報告と一緒に動く
		const one = await w.order('one', 'ok');
		assert.equal((await w.reach(one.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		// 管制が落ちている間の変化に、戻った後で追いつく
		await w.stop(w.control, 'SIGKILL');
		await declare(['m2', 'm3']);
		await sleep(3000);
		await w.open_control();
		await until('追いつく', () => models() === 'm2,m3', 120_000);
		// 写しを捨てても、全部が戻る
		await w.stop(w.control);
		for (const name of ['mirror.db', 'mirror.db-wal', 'mirror.db-shm']) rmSync(w.file(`db/${name}`), { force: true });
		await w.open_control();
		await until('写しを作り直す', () => models() === 'm2,m3', 120_000);
		// ワーカーが上がり直すと、Nexus が申告し直すまで能力は無い
		await w.stop(w.worker, 'SIGKILL');
		await w.open_worker();
		await until('申告が消える', () => mirror()[`worker/${kWorker}`]?.capabilitiesUntil === null && models() === '', 90_000);
		await declare(['m4'], 8);
		await until('申告が戻る', () => models() === 'm4', 60_000);
		await until('期限が切れると消える', () => models() === '', 60_000);
		// 判定の記録: 管制が受ける台帳を持つまで、受けたとは言わない
		const event = { eventId: 'e1', evaluationId: 'v1', ruleId: 'git.push', sequence: 1, observedAt: new Date().toISOString(), severity: 'error', decision: 'deny', summary: '承認が要る', evidenceRef: null };
		const batch = { schemaVersion: 1, kind: 'events', orgId: 'org', environmentId: 'env', workerId: kWorker, workflowRunId: 'r1', nodeId: 'n1', attempt: 1, events: [event] };
		const kept = await say('harness', batch);
		assert.deepEqual([kept.status, kept.body.error], [503, 'harness_not_kept']);
		assert.equal((await say('harness', { ...batch, events: [{ ...event, command: 'git push' }] })).status, 400);
		const written = readFileSync(w.file('db/mirror.db'), 'latin1') + w.read('worker.log');
		for (const secret of [w.tokens[kSite], w.credentials['head-office'], w.secrets.run, w.admin]) assert.ok(!written.includes(secret));
		return '既定は切。入れると、様子と能力が管制の写しに出て、管制・写し・ワーカーのどれが落ちても追いつき、期限の切れた能力は消える';
	},
	async versions(w) {
		const tool = w.file('tool');
		copyFileSync(kShell, tool);
		chmodSync(tool, 0o755);
		await w.product('job', 'sleep 4; exit 0', { executable: tool });
		w.launcher();
		const ended = ['succeeded', 'failed', 'unknown'];
		const one = await w.order('one', 'job');
		await until('製品が始まる', () => w.starts('one') === 1);
		// 動いている間に、定義の版とワーカーの版を替える。動いている物は前の版のまま終わる
		await w.product('job', 'exit 0', { executable: tool, version: '2' });
		w.more.worker = { EXCUBITOR_SERVICE_VERSION: 'next' };
		await w.stop(w.worker);
		await w.open_worker();
		assert.equal((await w.worker_status()).version, 'next');
		const first = await w.reach(one.run.requestId, ended, 60_000);
		assert.deepEqual([first.state, first.workflow.version], ['succeeded', '1']);
		// 前の版の依頼は、近い版に読み替えずに断る。新しい版は通る
		const old = await w.order('old', 'job');
		assert.deepEqual([old.run.state, old.run.reason], ['denied', 'workflow_version_mismatch']);
		const two = await w.order('two', 'job', 'head-office', { version: '2' });
		assert.equal((await w.reach(two.run.requestId, ended, 60_000)).state, 'succeeded');
		// 実行ファイルだけが替わると、登録と違うので始まらない。登録し直すと動く
		appendFileSync(tool, '\n');
		const three = await w.order('three', 'job', 'head-office', { version: '2' });
		await until('許しが出ずに終わる', () => w.near.seen.some((each) => each.call === 'claim' && JSON.parse(each.body).granted === false));
		await sleep(2000);
		assert.equal(w.starts('three'), 0);
		assert.notEqual((await w.run(three.run.requestId)).state, 'succeeded');
		await w.product('job', 'exit 0', { executable: tool, version: '3' });
		const four = await w.order('four', 'job', 'head-office', { version: '3' });
		assert.equal((await w.reach(four.run.requestId, ended, 60_000)).state, 'succeeded');
		for (const name of ['one', 'two', 'four']) assert.equal(w.starts(name), 1);
		return '動いている間に定義とワーカーの版を替えても、その仕事は前の版で終わる。前の版の依頼と、登録と違う実行ファイルは始まらない';
	},
	async heavy_tests(w) {
		// 軽い段は本社、重いテストは別の環境。名前ごとの特別扱いは無く、登録した起動先だけで決まる
		await w.product('light', 'sleep 1; exit 0');
		await w.product('tests', `sleep ${kRoute === 'gate-short' ? 40 : 5}; test "$3" != bad`, { inputKeys: ['name', 'base', 'head', 'manifest'], targets: ['heavy'] });
		await w.open_heavy();
		w.launcher();
		const heavy = w.heavy_launcher();
		const ended = ['succeeded', 'failed', 'unknown'];
		const tests = (name, head) => w.order(name, 'tests', 'heavy', { input: { base: 'b1', head, manifest: 'm1' } });
		const good = await tests('good', 'h1');
		await until('重いテストが始まる', () => w.starts('good') === 1);
		// 重いテストの間も、本社の仕事は進む
		const light = await w.order('light', 'light');
		assert.equal((await w.reach(light.run.requestId, ended)).state, 'succeeded');
		assert.equal(w.running('good').length, 1);
		// 本社の起動先では、この仕事を頼めない。同じ依頼の送り直しは動かない
		assert.equal((await w.order('stray', 'tests', 'head-office', { input: { base: 'b1', head: 'h1', manifest: 'm1' } })).run.reason, 'target_out_of_scope');
		assert.ok((await tests('good', 'h1')).duplicate);
		// 本社のワーカーは、別の環境に任せた割当を実行できない
		const attempt = JSON.parse(w.heavy_near.seen.findLast((each) => each.call === 'reserved' && each.body.includes('attemptId')).body).reserved.at(-1).attemptId;
		const thief = w.start('runner-thief', resolve(options.runner), ['--config', w.file('runner.json')], {}, 'pipe');
		thief.stdin.end(`${JSON.stringify({ schemaVersion: 1, attemptId: attempt, ledgerEpoch: w.epoch, service: 'e2e', operation: 'tests', profile: 'cpu', target: 'heavy' })}\n`);
		assert.equal(await thief.gone, 4);
		assert.equal((await w.reach(good.run.requestId, ended, 60_000)).state, 'succeeded');
		// 落ちたテストは failed のまま。自動ではやり直さない
		const bad = await tests('bad', 'bad');
		assert.equal((await w.reach(bad.run.requestId, ended, 60_000)).state, 'failed');
		// 任せた環境が居ない間は待つだけで、ほかの環境へは回さない。戻れば 1 回だけ動く
		await w.stop(heavy);
		await w.stop(w.heavy, 'SIGKILL');
		const later = await tests('later', 'h2');
		await sleep(5000);
		assert.equal((await w.run(later.run.requestId)).state, 'reserved');
		await w.open_heavy();
		w.heavy_launcher();
		assert.equal((await w.reach(later.run.requestId, ended, 60_000)).state, 'succeeded');
		for (const name of ['good', 'bad', 'later', 'light']) assert.equal(w.starts(name), 1);
		return '重いテストだけが別の環境で動き、結果と失敗が管制に返る。その環境が居ない間は待ち、勝手に回さず、やり直さない';
	},
	async lost_answers(w) {
		await w.product('ok', 'sleep 1; exit 0');
		for (const name of ['receipt', 'claim', 'finish']) w.near.drop.set(name, 1);
		w.launcher();
		const { run } = await w.order('one', 'ok');
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'succeeded');
		await until('受付と結果の送り直し', () => w.near.count('receipt') === 2 && w.near.count('finish') === 2);
		assert.equal(w.near.count('claim'), 2);
		assert.equal(w.starts('one'), 1);
		// 起動の許しの返事を失ったら、起動しない
		w.near.drop.set('launch', 1);
		const lost = await w.order('two', 'ok');
		await w.reach(lost.run.requestId, 'launching');
		await sleep(4000);
		assert.equal(w.starts('two'), 0);
		assert.equal((await w.run(lost.run.requestId)).state, 'launching');
		return '受付・許し・結果の返事を 1 回ずつ捨てても、製品は 1 回だけ。起動の許しの返事を捨てると 0 回で、二度は起動しない';
	},
	async cut_line(w) {
		await w.product('ok', 'sleep 3; exit 0');
		w.launcher();
		const { run } = await w.order('one', 'ok');
		await until('製品が始まる', () => w.starts('one') === 1);
		w.wire.cut();
		await until('切れている間に製品が終わる', () => w.running('one').length === 0);
		await sleep(2000);
		assert.notEqual((await w.run(run.requestId)).state, 'succeeded');
		w.wire.mend();
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		assert.equal(w.starts('one'), 1);
		return 'ワーカーと管制の間を切り、その間に仕事が終わっても、つながり直した後に結果が入る。製品は 1 回だけ';
	},
	async restarts(w) {
		await w.product('ok', 'sleep 4; exit 0');
		const launcher = w.launcher();
		const { run } = await w.order('one', 'ok');
		await until('製品が始まる', () => w.starts('one') === 1);
		await w.stop(launcher, 'SIGKILL'); // 起動役・ワーカー・管制を、仕事の途中で強制して落とす
		await w.stop(w.worker, 'SIGKILL');
		await w.stop(w.control, 'SIGKILL');
		assert.equal(w.running('one').length, 1);
		await sleep(4000);
		await w.open_control();
		await w.open_worker();
		w.launcher('launcher-again');
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		assert.equal(w.starts('one'), 1);
		const next = await w.order('two', 'ok');
		assert.equal((await w.reach(next.run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'succeeded');
		return '仕事の途中で起動役・ワーカー・管制を強制終了しても、仕事は続き、上げ直した後に結果が入る。次の依頼も通る';
	},
	async kept_result(w) {
		await w.product('ok', 'sleep 2; exit 0');
		w.launcher();
		const { run } = await w.order('one', 'ok');
		await until('製品が始まる', () => w.starts('one') === 1);
		await w.stop(w.control, 'SIGKILL');
		await until('ワーカーが結果を預かり、ランナーが終わる', () => w.near.seen.some((each) => each.call === 'finish' && each.status === 202) && w.read('runner.log').includes('the result is kept'), 60_000);
		await w.stop(w.worker, 'SIGKILL'); // 預かったまま落ちて、管制が居ない間に上がる
		await w.open_worker();
		assert.equal((await w.worker_status()).results.undelivered, 1);
		await w.open_control();
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		await until('控えから消える', async () => (await w.worker_status()).results.undelivered === 0);
		assert.equal(w.starts('one'), 1);
		return '管制が居ない間に終わった仕事の結果をワーカーが預かり、ランナーは終わる。ワーカーを強制終了しても、上げ直した後に結果が入る';
	},
	async doubles(w) {
		await w.product('ok', 'sleep 2; exit 0');
		w.launcher('launcher-1');
		w.launcher('launcher-2');
		const ids = [];
		for (let i = 0; i < 4; ++i) {
			const { run } = await w.order(`job-${i}`, 'ok');
			ids.push(run.requestId);
			assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'succeeded');
		}
		for (let i = 0; i < 4; ++i) assert.equal(w.starts(`job-${i}`), 1);
		// 同じ試行の番号で、ランナーをもう 2 つ動かす (終わった後と、動いている間)
		const { run } = await w.order('last', 'ok');
		await until('製品が始まる', () => w.starts('last') === 1);
		const attempts = w.near.seen.filter((each) => each.call === 'reserved').flatMap((each) => JSON.parse(each.body).reserved ?? []);
		for (const attempt of [attempts[0], attempts.at(-1)]) {
			const extra = w.start('runner-extra', resolve(options.runner), ['--config', w.file('runner.json')], {}, 'pipe');
			extra.stdin.end(`${JSON.stringify({ schemaVersion: 1, attemptId: attempt.attemptId, ledgerEpoch: attempt.ledgerEpoch, service: attempt.service, operation: attempt.operation, profile: attempt.profile, target: attempt.target })}\n`);
			assert.equal(await extra.gone, 4);
		}
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'succeeded');
		assert.equal(w.starts('last'), 1);
		assert.equal(w.starts('job-0'), 1);
		return '起動役を 2 つ動かしても、1 つの依頼で製品は 1 回だけ (5 件)。同じ番号のランナーは許しが出ずに終わる';
	},
	async cancel(w) {
		await w.product('long', 'setsid sh -c "sleep 300; :" "$1" & (trap "" TERM; sleep 300) & wait', { timeLimitSec: 600 });
		w.launcher();
		const { run } = await w.order('one', 'long');
		await until('製品と子が動く', () => w.running('one').length >= 2);
		assert.equal((await call(w.ports.control, 'POST', `/v1/session-runs/requests/${run.requestId}/cancel`, { body: {} })).status, 200);
		const done = await w.reach(run.requestId, ['cancelled', 'failed', 'unknown', 'succeeded'], 60_000);
		assert.equal(done.state, 'cancelled');
		assert.equal(w.running('one').length, 0);
		return '動いている仕事を取り消すと、別のセッションに逃げた子まで止まり、cancelled になる';
	},
	async leftover(w) {
		await w.product('leaves', 'setsid sh -c "trap \\"\\" TERM; while :; do sleep 1; done" "$1" & sleep 1; exit 0', { cleanupSec: 6 });
		w.launcher();
		const { run } = await w.order('one', 'leaves');
		const done = await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 60_000);
		assert.equal(w.running('one').length, 0);
		assert.equal(done.state, 'succeeded');
		return '製品が終わった後に残る子 (止めてと頼んでも聞かない物) を、強制して止めてから結果を返す';
	},
	async cloud_cli(w) {
		// 提供元の通信の出口のふり。資格の見出しを付けて、管制へ渡す。本物では、この道はまだ閉じている
		w.egress = await new HttpDoor(w.ports.control, { 'x-concordia-exchange-credential': w.credentials['claude-cloud-a'] }).open();
		w.doors.push(w.egress);
		await w.product('ok', 'sleep 1; exit 0');
		// 偽の CLI (起動役は実行ファイルだけを受けるので、sh に読ませる): 言われた文から番号を読み、「クラウドの中」でランナーを始めて、すぐ終わる
		writeFileSync(w.file('claude'), `#!/bin/sh
echo called >> cli-calls
[ "$1" = --cloud ] || exit 9
set -- $2
printf '{"schemaVersion":1,"attemptId":"%s","ledgerEpoch":"%s","service":"e2e","operation":"ok","profile":"cpu","target":"claude-cloud-a"}\\n' "$2" "$3" |
	setsid ${resolve(options.runner)} --config ${w.file('runner-cloud.json')} > /dev/null 2>> cloud-runner.log
`);
		writeFileSync(w.file('terminal'), '#!/bin/sh\necho opened >> windows\nexec "$@"\n');
		chmodSync(w.file('terminal'), 0o755);
		w.launcher('launcher', { site: kCloudSite, cc: { http_url: `http://127.0.0.1:${w.ports.control}` }, targets: {
			'claude-cloud-a': { type: 'claude-cli', mode: 'window', command: kShell, args: [w.file('claude'), '--cloud', 'run {attemptId} {ledgerEpoch}'], cwd: w.dir, terminal: [w.file('terminal')] },
		} });
		const { run } = await w.order('one', 'ok', 'claude-cloud-a');
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'succeeded');
		await sleep(2500);
		assert.equal(w.starts('one'), 1);
		assert.equal(w.read('cli-calls').trim(), 'called');
		assert.equal(w.read('windows').trim(), 'opened');
		return '起動役が窓を 1 つ開いて (偽の) CLI を 1 回呼び、その先のランナーの結果が台帳に入る';
	},
	async branch_result(w) {
		await w.open_branches('twice'); // クラウドの AI が、うっかり 2 度始める
		await w.product('ok', 'mkdir "$2/shots"; echo picture > "$2/shots/1.png"; sleep 1; exit 0', { filesDir: w.file('made') });
		w.branch_launcher();
		const { run } = await w.order('one', 'ok', 'claude-branch', { attempt: kAttempt });
		const ended = await w.reach(run.requestId, ['succeeded', 'failed', 'unknown', 'expired'], 90_000);
		assert.equal(ended.state, 'succeeded', JSON.stringify(ended));
		for (const line of kAttemptEnv) assert.ok(w.read('env-one').split('\n').includes(line));
		const { evidence } = ended;
		assert.equal(evidence.repository, 'ludiars/runs');
		assert.equal(evidence.files.count, 1);
		assert.equal(w.git('show', `${evidence.files.commit}:shots/1.png`), 'picture\n');
		assert.equal(JSON.parse(w.git('show', `${evidence.commit}:run.json`)).finish.body.outcome, 'succeeded');
		await sleep(8000);
		assert.equal(w.starts('one'), 1);
		assert.deepEqual(w.git('for-each-ref', '--format=%(refname)').trim().split('\n'), ['', '-cc', '-files'].map((end) => `refs/heads/${evidence.ref}${end}`));
		// 公開されうる場所に、鍵・資格・トークンが無い
		const all = execFileSync('git', ['-C', w.branches, 'log', '--all', '-p', '--format=%an %ae %B'], { encoding: 'utf8' });
		for (const secret of [w.credentials['claude-branch'], w.credentials['head-office'], w.tokens[kSite], w.worker_tokens[kWorker], w.admin, w.near.seen.map((each) => each.call === 'claim' && JSON.parse(each.body).key).find(Boolean)]) assert.ok(!secret || !all.includes(secret));
		assert.ok(w.near.count('claim') >= 1 && !/"(key|nonce)"/.test(all));
		return 'クラウドの中のランナーは枝に書くだけで、実行権も結果も、画像 1 枚も台帳から辿れる。2 度始めても動くのは 1 回';
	},
	...(options['launcher-api'] ? {
		// 本社の画面も CLI も使わず、ルーティンの API で始める。結果は、いつもと同じ枝で戻る
		async routine(w) {
			await w.open_branches();
			await w.product('ok', 'sleep 1; exit 0');
			await w.routine_launcher();
			const { run } = await w.order('one', 'ok', 'claude-branch');
			const ended = await w.reach(run.requestId, ['succeeded', 'failed', 'unknown', 'expired'], 60_000);
			assert.equal(ended.state, 'succeeded', JSON.stringify(ended));
			const [asked, ...more] = w.routine.asked;
			assert.deepEqual([asked.method, asked.path, more.length], ['POST', '/v1/claude_code/routines/trig_e2e/fire', 0]);
			assert.equal(asked.headers.authorization, 'Bearer test-routine-token');
			assert.ok(!/one|name|e2e"/.test(asked.body.text)); // 依頼の中身は、API へ送らない
			assert.equal(w.starts('one'), 1);
			assert.deepEqual(ended.receipt, { result: 'accepted', remoteId: 'session_e2e1' });
			const kept = execFileSync('git', ['-C', w.branches, 'log', '--all', '-p'], { encoding: 'utf8' }) + ['launcher.log', 'worker.log', 'control.log'].map((name) => w.read(name)).join();
			assert.ok(!kept.includes('test-routine-token'));
			return '頼みから、ルーティンの API が 1 回呼ばれ、セッションの中のランナーの結果が枝から台帳に入る。窓も CLI も使わない';
		},
		// 答えを失った: セッションはできていた。送り直さず、結果は受け取る。人が同じ頼みをもう 1 度送っても、仕事は 1 回
		async routine_lost(w) {
			await w.open_branches();
			await w.product('ok', 'sleep 6; exit 0');
			await w.routine_launcher('lost');
			const { run } = await w.order('one', 'ok', 'claude-branch');
			await w.reach(run.requestId, ['running'], 60_000);
			w.routine.start(JSON.parse(w.routine.asked[0].body.text), 2);
			assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown', 'expired'], 60_000)).state, 'succeeded');
			await sleep(3000);
			assert.deepEqual([w.routine.asked.length, w.starts('one')], [1, 1]);
			return '起動の答えを失っても送り直さず、できていたセッションの結果を受け取る。同じ頼みのセッションが 2 つあっても、仕事は 1 回';
		},
		// 1 時間の上限: 断られた 1 件は失敗として残る。明けるまで、管制は次の依頼を断り、API は呼ばれない。明けた後の依頼は始まる
		async routine_limit(w) {
			await w.open_branches();
			await w.product('ok', 'exit 0');
			await w.routine_launcher(429);
			const over = ['succeeded', 'failed', 'unknown', 'expired', 'denied'];
			const first = await w.reach((await w.order('one', 'ok', 'claude-branch')).run.requestId, over);
			assert.deepEqual([first.state, first.reason], ['failed', 'launch_refused:usage_limit']);
			const second = await w.reach((await w.order('two', 'ok', 'claude-branch')).run.requestId, over);
			assert.deepEqual([second.state, second.reason, w.routine.asked.length], ['denied', 'usage_limit', 1]);
			await sleep(7000);
			const third = await w.reach((await w.order('three', 'ok', 'claude-branch')).run.requestId, over, 60_000);
			assert.equal(third.state, 'succeeded', JSON.stringify(third));
			assert.deepEqual([w.routine.asked.length, w.routine.sessions.length, w.starts('one'), w.starts('two'), w.starts('three')], [2, 1, 0, 0, 1]);
			return '1 時間の上限で断られたら、明けるまで API を呼ばず、次の依頼は管制が断る。明けた後の依頼は 1 回で始まる';
		},
	} : {}),
	...(options['launcher-api'] && options['session-task'] ? {
		// 登録したプログラムではなく、セッションの Claude が考えて答える。頼みは許しの後にだけ見え、答えはファイルとして枝で戻る
		async routine_answer(w) {
			await w.open_branches();
			const dir = w.file('cc-task');
			await w.product('ok', '', {
				executable: realpathSync(resolve(options['session-task'])), inputKeys: ['task'], textKeys: ['task'], targets: ['claude-branch'], filesDir: w.file('made'), more: { inputDir: w.file('asked') },
				args: ['--dir', dir, '--out', '{filesDir}', '--task-file', '{inputFile.task}'], eligibility: { heavyWork: true, needsLlm: true, capture: false },
			});
			await w.routine_launcher();
			const claude = async (answer, mark) => {
				await until('頼みがセッションに見える', () => existsSync(join(dir, 'task.md')), 30_000);
				const task = readFileSync(join(dir, 'task.md'), 'utf8');
				writeFileSync(join(dir, 'answer', 'answer.md'), answer(task));
				writeFileSync(join(dir, 'done'), mark);
			};
			const long = `--2 と 3 を足す\n\t"; exit 1; #\n${'長い説明。'.repeat(1000)}\n`; // 約 15,000 バイト
			const { run } = await w.order('one', 'ok', 'claude-branch', { input: { name: undefined, task: long } });
			await claude((task) => `${task}答え: 5\n`, 'ok');
			const ended = await w.reach(run.requestId, ['succeeded', 'failed', 'unknown', 'expired'], 60_000);
			assert.equal(ended.state, 'succeeded', JSON.stringify(ended));
			assert.equal(w.git('show', `${ended.evidence.files.commit}:answer.md`), `${long}答え: 5\n`);
			await until('頼みのファイルが消える', () => readdirSync(w.file('asked')).length === 0); // ランナーが終わる時に消す
			assert.ok(!w.routine.asked[0].body.text.includes('足す')); // 頼みの中身は、API へは送らない
			// 次のセッションは、新しい機械で始まる。できなかった時は、わけだけが戻る
			rmSync(dir, { recursive: true });
			const second = await w.order('two', 'ok', 'claude-branch', { input: { name: undefined, task: 'できないこと' } });
			await claude(() => 'わけ\n', 'failed');
			const gave_up = await w.reach(second.run.requestId, ['succeeded', 'failed', 'unknown', 'expired'], 60_000);
			assert.equal(gave_up.state, 'failed', JSON.stringify(gave_up));
			assert.equal(w.git('show', `${gave_up.evidence.files.commit}:answer.md`), 'わけ\n');
			assert.deepEqual([(await w.answer(run.requestId)).body.answer.text, (await w.answer(second.run.requestId)).body.answer.text], [`${long}答え: 5\n`, 'わけ\n']);
			assert.equal(w.routine.asked.length, 2);
			return 'セッションの Claude の答えがファイルとして枝で戻り、台帳から辿れる。できなかった時は失敗になり、わけが戻る';
		},
	} : {}),
	...(options.kit ? {
		// 経路 A: 本社の窓で CLI を開き、クラウドに置いた 1 組で Claude が答える
		async cloud_kit(w) {
			await w.open_kit();
			w.launcher('launcher', {
				results: { repository: 'ludiars/runs', remote: w.branches, work_dir: w.file('nexus-runs'), visibility: 'public', poll_sec: 1 },
				targets: { 'claude-branch': { type: 'claude-cli', mode: 'window', command: kShell, args: [w.file('claude'), '--cloud', 'cc-run/steps.md に書かれたとおりに、試行の番号 {attemptId}、世代 {ledgerEpoch} の仕事を 1 件だけする。'], cwd: w.dir, terminal: [w.file('terminal')] } },
			});
			await w.run_kit();
			return 'CLI で始めたセッションの Claude が、置いてある 1 組だけで頼みを受けて答えを戻す。同じ機械で 2 件目は始まらない';
		},
	} : {}),
	...(options.kit && options['launcher-api'] ? {
		// 経路 B: ルーティンの API から、同じ 1 組で
		async routine_kit(w) {
			await w.open_kit();
			await w.routine_launcher();
			w.routine.start = (payload) => w.routine.runners.push(spawn(kShell, [w.file('claude'), JSON.stringify(payload)], { cwd: w.dir, stdio: 'ignore' }));
			await w.run_kit();
			assert.equal(w.routine.asked.length, 2);
			return 'ルーティンで始めたセッションの Claude が、置いてある 1 組だけで頼みを受けて答えを戻す';
		},
	} : {}),
	async branch_cut(w) {
		await w.open_branches();
		await w.product('ok', 'sleep 12; exit 0', { timeLimitSec: 120 });
		const first = w.branch_launcher();
		const { run } = await w.order('one', 'ok', 'claude-branch');
		await w.reach(run.requestId, ['running'], 60_000);
		// 本社の起動役が止まり、その間にクラウドの仕事が終わる。ランナーは枝に結果を置いて終わる
		await w.stop(first);
		await until('ランナーが終わる', () => /the result is kept/.test(w.read('cloud-one.log')), 100_000);
		assert.equal((await w.run(run.requestId)).state, 'running');
		// 上がり直した起動役は、控えなしで、枝だけを見て続きを届ける
		w.branch_launcher();
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 40_000)).state, 'succeeded');
		assert.equal(w.starts('one'), 1);
		return '起動役が止まっている間に終わった仕事も、上がり直した起動役が枝から見つけて届ける';
	},
	async branch_github_down(w) {
		await w.open_branches();
		await w.product('ok', 'sleep 8; exit 0', { timeLimitSec: 120 });
		w.branch_launcher();
		const { run } = await w.order('one', 'ok', 'claude-branch');
		await w.reach(run.requestId, ['running'], 60_000);
		renameSync(w.branches, `${w.branches}-away`); // GitHub に届かない
		await until('製品が終わる', () => /ended: succeeded/.test(w.read('cloud-one.log')), 60_000);
		await sleep(4000);
		assert.equal((await w.run(run.requestId)).state, 'running');
		renameSync(`${w.branches}-away`, w.branches);
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		assert.equal(w.starts('one'), 1);
		return 'GitHub に届かない間に終わった仕事は、つながってから 1 回だけ届く';
	},
	async branch_cancel(w) {
		await w.open_branches();
		await w.product('ok', 'sleep 300', { timeLimitSec: 400 });
		w.branch_launcher();
		const { run } = await w.order('one', 'ok', 'claude-branch');
		await w.reach(run.requestId, ['running'], 60_000);
		assert.equal((await call(w.ports.control, 'POST', `/v1/session-runs/requests/${run.requestId}/cancel`)).status, 200);
		assert.equal((await w.reach(run.requestId, ['cancelled', 'failed', 'unknown', 'succeeded'], 60_000)).state, 'cancelled');
		assert.deepEqual(w.running('300'), []);
		return '取り消しは、次の報告の答えで枝からクラウドへ伝わり、製品が止まる';
	},
	async runner_killed(w) {
		await w.product('long', 'while :; do sleep 1; done', { timeLimitSec: 1200 });
		w.launcher();
		const { run } = await w.order('one', 'long');
		await until('製品が始まる', () => w.running('one').length === 1);
		const product = w.running('one')[0];
		const runner = Number(/^PPid:\s+(\d+)/m.exec(readFileSync(`/proc/${product}/status`, 'utf8'))[1]);
		assert.ok(readFileSync(`/proc/${runner}/cmdline`, 'utf8').includes(w.file('runner.json')));
		process.kill(runner, 'SIGKILL');
		await until('製品も終わる', () => w.running('one').length === 0, 5000);
		const done = await w.reach(run.requestId, ['unknown', 'succeeded', 'failed'], 400_000);
		assert.equal(done.state, 'unknown');
		assert.equal(w.starts('one'), 1);
		return 'ランナーを強制終了すると製品も止まり、5 分で unknown になる。自動では出し直さない';
	},
};

// Tailscale の道だけの筋書き。この道の身元は、Cernere の一覧で決まる
if (!kGate) Object.assign(scenarios, {
	async authority_lost(w) {
		await w.product('ok', 'sleep 30; exit 0');
		w.launcher();
		const one = await w.order('one', 'ok');
		await until('製品が始まる', () => w.starts('one') === 1);
		w.cernere.kill('SIGSTOP'); // Cernere が答えなくなる
		await sleep(25_000);
		const two = await w.order('two', 'ok');
		assert.equal((await w.reach(one.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		await sleep(3000);
		assert.equal(w.starts('two'), 0);
		assert.equal((await w.run(two.run.requestId)).state, 'reserved');
		w.cernere.kill('SIGCONT');
		assert.equal((await w.reach(two.run.requestId, ['succeeded', 'failed', 'unknown'], 120_000)).state, 'succeeded');
		assert.equal(w.starts('two'), 1);
		return 'Cernere が答えない間は新しい起動が 0 回で、動いていた仕事の結果は入る。戻ると 1 回だけ始まる';
	},
});

// 公開の道だけの筋書き
if (kGate) Object.assign(scenarios, {
	// ワークフローの段から: 段 → 台帳 → ワーカー → 製品 → 結果 → 次の段。人は最後の 1 回だけ答える
	async steps(w) {
		await w.product('build', 'sleep 1; exit 0', { inputKeys: ['item'] });
		await w.product('check', 'sleep 4; exit 0', { inputKeys: ['item'] });
		await w.open_ana();
		w.launcher();
		const flow = await w.author('two-steps', (job) => [job('build', 'build', 'check'), job('check', 'check', 'look')]);
		const ask = { startKey: 'k1', inputs: { item: 'one' } };
		const { run } = (await w.begin(flow, ask)).body;
		assert.equal((await w.begin(flow, ask)).body.run.id, run.id); // 同じ鍵・同じ入力の二度目
		assert.equal((await w.begin(flow, { startKey: 'k1', inputs: { item: 'other' } })).status, 409);
		const numbered = (node, attempt) => [`CONCORDIA_WORKFLOW_RUN_ID=${run.id}`, `CONCORDIA_WORKFLOW_NODE_ID=${node}`, `CONCORDIA_WORKFLOW_ATTEMPT=${attempt}`];
		const has = (lines) => lines.every((line) => w.read('env-one').split('\n').includes(line));
		await until('1 つ目の段の製品が始まる', () => w.starts('one') === 1);
		await until('番号が届く', () => has(numbered('build', 1)));
		// 2 つ目の段の仕事の途中で、管制を強制終了する
		await until('人を挟まずに 2 つ目の段の製品が始まる', () => w.starts('one') === 2, 60_000);
		await until('番号が届く', () => has(numbered('check', 1)));
		await w.stop(w.control, 'SIGKILL');
		await sleep(1000);
		await w.open_control();
		const look = await w.waits(run.id);
		assert.equal(w.starts('one'), 2);
		// 人が戻すと、回数が 2 になって、その段からもう 1 回だけ動く
		await w.decide(look, 'deny');
		await until('もう一度始まる', () => w.starts('one') === 3, 60_000);
		await until('2 回目の番号', () => has(numbered('build', 2)));
		await w.decide(await w.waits(run.id, look.id), 'allow');
		await until('終わる', async () => (await w.ana(`runs/${run.id}`)).body.run.status === 'completed');
		await sleep(2500);
		assert.equal(w.starts('one'), 4);
		return '画面の口から作って始めた 2 段が、確認なしで 1 回ずつ動いて次へ進む。管制を強制終了しても増えず、人が戻した分だけもう 1 回動く';
	},
	async steps_answer(w) {
		await w.open_branches();
		// クラウドの Claude の代わりの短い仕事。頼みの文と、前の答えを場所から読んだ物を、答えに書く
		const script = `echo "$$" >> starts-$1; [ -z "$3" ] || before=$(git -C ${w.branches} show "\${3##* }:answer.md"); { cat "$2"; printf ' <%s>' "$before"; } > "$4/answer.md"`;
		await w.product('ok', '', { inputKeys: ['item', 'task', 'previous'], textKeys: ['task'], filesDir: w.file('made'), more: { inputDir: w.file('asked') },
			args: ['-c', script, 'product', '{input.item}', '{inputFile.task}', '{input.previous}', '{filesDir}'] });
		w.branch_launcher();
		await w.open_ana();
		const asked = `2 と 3 を足す "; exit 1; #\n${'途中の式も書く。'.repeat(200)}`; // 改行があり、ふつうの欄の 500 バイトより長い
		const words = (job, id, next, more) => { const step = job(id, 'ok', next); Object.assign(step.with, { task: { text: id }, ...more }); return step; };
		const flow = await w.author('文で頼む', (job) => [words(job, 'write', 'review'), words(job, 'review', 'look', { previous: { ref: 'answer' } })],
			{ target: 'claude-branch', texts: { write: asked, review: '前の答えを見直す' } });
		const { body: { run } } = await w.begin(flow, { startKey: 'k1', inputs: { item: 'one' } });
		await w.waits(run.id);
		const { kicks } = (await w.ana(`runs/${run.id}`)).body;
		assert.equal(kicks.length, 2);
		const places = kicks.map((kick) => kick.answerPlace.split(' '));
		for (const place of places) assert.equal(place[0], 'ludiars/runs');
		const answers = places.map(([, ref, commit]) => {
			assert.equal(w.git('rev-parse', ref).trim(), commit);
			return w.git('show', `${commit}:answer.md`);
		});
		assert.deepEqual(answers, [`${asked} <>`, `前の答えを見直す <${asked} <>>`]);
		// 文は、仕事の口からだけ読める。運営の記録には、残っているかどうかだけが出る
		for (const [index, kick] of kicks.entries()) {
			assert.deepEqual(kick.kept, { state: 'kept', bytes: Buffer.byteLength(answers[index]), cut: false });
			assert.equal((await w.answer(kick.request)).body.answer.text, answers[index]);
		}
		const [card] = (await w.ana('decisions')).body.decisions;
		assert.deepEqual(card.request.at(-1), { name: 'answer', value: kicks[1].answerPlace, answerOf: kicks[1].request, kept: kicks[1].kept });
		assert.ok(!JSON.stringify([kicks, (await w.ana(`runs/${run.id}`)).body, card]).includes('途中の式も書く'));
		assert.equal(w.starts('one'), 2);
		return '段に書いた長い文が仕事に届き、その答えの場所を次の段が受け取って読む。人は、判断の前に答えの文を読める';
	},
	// 起動してはいけない物
	async steps_refused(w) {
		await w.product('ok', 'exit 0', { inputKeys: ['item'] });
		w.launcher();
		const steps = (bend) => (job) => [job('build', 'ok', 'look', bend)];
		// 既定: 見えるだけで、動かせる版にできない
		await w.open_ana({ projects: ['demo'] });
		const closed = await w.save('closed', steps());
		assert.equal((await w.ana(`workflows/${closed.uid}/activate`, { rev: 1, digest: closed.digest })).status, 409);
		await w.open_ana();
		const denied = async (name, flow) => {
			const { run } = (await w.begin(flow, { startKey: name, inputs: { item: name } })).body;
			const [kick] = await until(`${name} が断られる`, async () => { const { body } = await w.ana(`runs/${run.id}`); return body.run.state === 'stopped' && body.kicks; });
			assert.equal(kick.effect, 'none');
			assert.equal(w.starts(name), 0);
			return kick.agentSummary;
		};
		const said = {};
		for (const [name, bend] of Object.entries({ outside: { workflow: 'flow-unknown' }, version: { version: '9' }, target: { target: 'elsewhere' } })) said[name] = await denied(name, await w.author(name, steps(bend)));
		assert.equal(new Set(Object.values(said)).size, 3, JSON.stringify(said)); // 断った訳は、それぞれ別に出る
		const flow = await w.author('allowed', steps());
		// 人が止めた登録
		assert.equal((await w.human('/v1/admin/session-runs/workflows/flow-ok/state', { enabled: false })).status, 200);
		await denied('halted', flow);
		assert.equal((await w.human('/v1/admin/session-runs/workflows/flow-ok/state', { enabled: true })).status, 200);
		// 始める権限の無い人・本人と確かめられない要求では、実行もできない
		const start = { project: 'demo', flow: flow.uid, flowDigest: flow.digest, startKey: 'none', title: 't', inputs: { item: 'none' } };
		assert.equal((await w.human('/v1/ana/runs', start)).status, 403);
		await w.open_ana(undefined, { roles: ['workflow-editor', 'workflow-publisher', 'reviewer'] });
		assert.equal((await w.begin(flow, start)).status, 403);
		// 仕事の持ち主でない人が始めた実行は、始まっても仕事は動かない
		await w.open_ana({ projects: ['demo'], unattended: true, owner: 'someone-else' });
		await denied('stranger', flow);
		await sleep(2500);
		assert.equal(w.starts('none'), 0);
		return '既定では頼めない。入れても、登録の外・違う版・違う起動先・止めた登録・権限の無い人・持ち主でない人では、製品は 0 回';
	},
	async socket_lost(w) {
		await w.product('ok', 'sleep 1; exit 0');
		w.launcher();
		const route = async () => (await w.worker_status()).control.route;
		w.wire.allow_sockets(true);
		await until('WSS が開く', async () => (await route()) === 'wss', 70_000);
		w.wire.allow_sockets(false); // 入り口が WebSocket だけを切って、通さなくなる
		await until('要求 1 つずつの道に替わる', async () => (await route()) === 'https');
		const one = await w.order('one', 'ok');
		assert.equal((await w.reach(one.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		assert.equal(await route(), 'https');
		w.wire.allow_sockets(true);
		await until('WSS に戻る', async () => (await route()) === 'wss', 70_000);
		const two = await w.order('two', 'ok');
		assert.equal((await w.reach(two.run.requestId, ['succeeded', 'failed', 'unknown'])).state, 'succeeded');
		assert.equal(w.starts('one') + w.starts('two'), 2);
		return 'WSS だけが切れても、要求 1 つずつの道で依頼が最後まで進み、戻れば WSS に戻る。製品は 1 回ずつ';
	},
	async cernere_lost(w) {
		await w.product('ok', 'sleep 2; exit 0');
		w.launcher();
		const running = await w.order('running', 'ok');
		await until('製品が始まる', () => w.starts('running') === 1);
		await w.web_cernere.stop();
		assert.equal((await w.reach(running.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		// ワーカーは管制が確かめるので、新しい仕事も進む
		const fresh = await w.order('fresh', 'ok');
		assert.equal((await w.reach(fresh.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		// 管制が起動し直しても、ワーカーはつながる
		await w.stop(w.control, 'SIGKILL');
		await w.open_control();
		await until('ワーカーが戻る', async () => (await w.listed())?.lastSeenAt, 90_000);
		const again = await w.order('again', 'ok');
		assert.equal((await w.reach(again.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		// 人の操作だけが止まる
		const refused = await w.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {});
		assert.equal(refused.status, 503, JSON.stringify(refused.body));
		await w.web_cernere.start();
		await until('人の操作が戻る', async () => (await w.screen('/v1/admin/worker-tokens')).status === 200, 60_000);
		assert.equal((await w.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {})).status, 200);
		return 'Cernere が止まっても、つながっているワーカーは切れず、新しい仕事も管制の再起動の後も進む。止まるのは、人のログインとトークンの発行・取り消しだけ';
	},
	async only_signed_in(w) {
		const path = '/v1/admin/worker-tokens';
		const ask = { worker: kHeavy, sites: [kHeavySite], days: 30 };
		const refused = {
			loopback: await call(w.ports.control, 'POST', path, { body: ask }),
			admin_token: await w.human(path, ask),
			no_cookie: await browse(w.ports.control, 'POST', path, { body: ask }),
			forged_cookie: await w.screen(path, ask, { cookie: `${w.cookie.split('=')[0]}=ces_${'a'.repeat(43)}` }),
			forged_login: await browse(w.ports.control, 'POST', path, { body: ask, headers: { 'cf-access-jwt-assertion': 'e30.e30.e30' } }),
			other_origin: await w.screen(path, ask, { origin: 'https://evil.example' }),
			other_site: await w.screen(path, ask, { 'sec-fetch-site': 'cross-site' }),
		};
		assert.deepEqual(Object.fromEntries(Object.entries(refused).map(([name, { status }]) => [name, status])), { loopback: 403, admin_token: 403, no_cookie: 401, forged_cookie: 401, forged_login: 403, other_origin: 403, other_site: 403 });
		// 同じログインで出せて、見えるのは 1 度だけ。だれが出したかが残る
		const token = await w.issue(kHeavy, [kHeavySite]);
		const listed = await w.human_reads(path);
		assert.ok(!JSON.stringify(listed.body).includes(token.slice(4)));
		assert.match(listed.body.workers.find((row) => row.service === kHeavy).issuedBy, /^[0-9a-f-]{36}$/);
		assert.equal((await w.screen(path, ask)).status, 409);
		for (const name of ['cc.db', 'cc.db-wal']) if (existsSync(w.file(`db/${name}`))) assert.ok(!readFileSync(w.file(`db/${name}`), 'latin1').includes(token));
		// 取り違えと、作り物のトークン
		assert.equal((await w.check_worker()).code, 0);
		const wrong = await w.check_worker({ CONCORDIA_WORKER_TOKEN: token });
		assert.deepEqual([wrong.code, /別の名前/.test(wrong.said)], [1, true]);
		assert.equal((await w.check_worker({ CONCORDIA_WORKER_TOKEN: `ccw_${'a'.repeat(43)}` })).code, 1);
		// 組織から外した管理者は、もう出せない
		await w.web_cernere.remove_admin();
		const removed = await w.screen(`${path}/${kHeavy}/rotate`, { days: 30 });
		assert.ok([401, 403].includes(removed.status), JSON.stringify(removed));
		// 記録に、トークンは出ない
		for (const log of ['control.log', 'worker.log', 'check.log']) for (const secret of [token, w.worker_tokens[kWorker]]) assert.ok(!w.read(log).includes(secret), log);
		return 'トークンを出せるのは、Cernere でログインした管理者の画面だけ。管理トークン・同じ機械・作り物の Cookie・別の画面からの送信は全部断る。組織から外すと出せなくなる';
	},
	// 端末から頼み、画面で許す。--cli が要る
	async by_terminal(w) {
		const start = (...args) => {
			const child = w.start('cli', resolve(options.cli), ['worker-token', ...args], { CONCORDIA_BASE_URL: `http://127.0.0.1:${w.ports.control}`, CONCORDIA_ADMIN_TOKEN: w.admin }, 'pipe');
			child.said = '';
			child.stdout.on('data', (data) => { child.said += data; });
			return child;
		};
		const codes = () => [...w.read('cli.log').matchAll(/^ {2}([A-Z2-9]{4}-[A-Z2-9]{4})$/gm)].map(([, code]) => code);
		const path = (code, rest = '') => `/v1/admin/worker-tokens/requests/${code}${rest}`;
		const issue = start('issue', '--worker', kHeavy, '--sites', kHeavySite, '--days', '7');
		const code = await until('合言葉が出る', () => codes()[0]);
		// 頼んだだけでは何も変わらない。管理トークンでは許せず、中身も見られない
		assert.equal((await w.human(path(code, '/approve'), {})).status, 403);
		assert.equal((await w.human_reads(path(code))).status, 403);
		assert.equal(await w.listed(kHeavy), undefined);
		const asked = await w.screen(path(code));
		assert.deepEqual(asked.body, { action: 'issue', worker: kHeavy, sites: [kHeavySite], days: 7 });
		const approved = await w.screen(path(code, '/approve'), {});
		assert.equal(approved.body.state, 'approved');
		assert.ok(!JSON.stringify(approved.body).includes('ccw_')); // 許した画面には値が出ない
		assert.equal((await w.screen(path(code, '/approve'), {})).status, 404); // 2 度は許せない
		assert.equal(await issue.gone, 0);
		assert.match(issue.said, /^ccw_[A-Za-z0-9_-]{43}\n$/); // 標準出力は値だけ
		w.worker_tokens[kHeavy] = issue.said.trim();
		assert.equal((await w.check_worker(w.gate_env(kHeavy))).code, 0);
		assert.ok(!w.read('cli.log').includes(issue.said.trim()));
		// 断る
		const revoke = start('revoke', '--worker', kHeavy);
		const second = await until('2 つ目の合言葉', () => codes()[1]);
		assert.equal((await w.screen(path(second, '/decline'), {})).body.state, 'declined');
		assert.equal(await revoke.gone, 1);
		assert.equal((await w.check_worker(w.gate_env(kHeavy))).code, 0);
		return '端末から頼むと合言葉が出て、ログインした管理者が画面で許した時だけ、その端末にトークンが 1 度出る。断れば何も変わらない';
	},
	async revoked(w) {
		await w.product('ok', 'sleep 1; exit 0');
		w.launcher();
		if (kRoute === 'gate') await until('WSS が開く', async () => (await w.listed()).connected, 70_000);
		const began = Date.now();
		assert.equal((await w.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {})).status, 200);
		if (kRoute === 'gate') await until('接続が切れる', async () => (await w.worker_status()).control.route !== 'wss');
		const cut = Date.now() - began;
		assert.equal((await w.check_worker()).code, 1);
		const { run } = await w.order('one', 'ok');
		await sleep(5000);
		assert.equal(w.starts('one'), 0);
		assert.equal((await w.run(run.requestId)).state, 'reserved');
		await w.stop(w.worker);
		await w.issue(kWorker, [kSite]);
		await w.open_worker();
		assert.equal((await w.reach(run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		assert.equal(w.starts('one'), 1);
		return `取り消した機械は${kRoute === 'gate' ? ` ${cut} ミリ秒で切れて` : ''}何も始められず、新しいトークンを置くと、待っていた依頼が 1 回だけ動く`;
	},
	async rotated(w) {
		await w.product('ok', 'sleep 1; exit 0');
		w.launcher();
		const old = w.worker_tokens[kWorker];
		const made = await w.screen(`/v1/admin/worker-tokens/${kWorker}/rotate`, { days: 30 });
		assert.equal(made.status, 200, JSON.stringify(made.body));
		// 置き換えるまで、前のトークンで動き続ける
		const one = await w.order('one', 'ok');
		assert.equal((await w.reach(one.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		await w.stop(w.worker);
		w.worker_tokens[kWorker] = made.body.token;
		await w.open_worker();
		const two = await w.order('two', 'ok');
		assert.equal((await w.reach(two.run.requestId, ['succeeded', 'failed', 'unknown'], 60_000)).state, 'succeeded');
		assert.ok((await w.listed()).previousUntil);
		assert.equal((await w.check_worker({ CONCORDIA_WORKER_TOKEN: old })).code, 0);
		assert.equal(w.starts('one') + w.starts('two'), 2);
		return 'トークンを入れ替えても仕事が止まらず、控えもそのまま使える。前の物は 1 時間だけ残る';
	},
});

if (kGate && options['nexus-loop']) Object.assign(scenarios, {
	// 申告 → 持ち主が認める → 点検 → 受け取り → 起動 → 結果 → 次の周 (人に聞く作業)
	async loop(w) {
		await w.open_loop();
		const first = w.actio.add('画面の文字を直す', '設定画面の文字を直す', '2026-12-01T00:00:00.000Z');
		const second = w.actio.add('古いデータを削除する', '使っていない行を消す', '2026-12-02T00:00:00.000Z');
		w.nexus_loop();
		const site = async () => (await w.screen('/v1/nexus/settings')).body.sites?.find((each) => (each.siteId ?? each.site_id ?? each.site) === kSite);
		const asked = await until('設定が、認めるのを待つ', async () => (await site())?.request?.requestId, 60_000);
		await sleep(22_000); // もう 1 周しても、認めるまでは始まらない
		w.nothing_started();
		assert.equal((await w.human(`/v1/nexus/settings/${kSite}/approve`, { requestId: asked })).status, 403); // 管理トークンでは認められない
		const approved = await w.screen(`/v1/nexus/settings/${kSite}/approve`, { requestId: asked });
		assert.equal(approved.status, 200, JSON.stringify(approved.body));
		await until('1 つ目が終わり、印が付く', () => first.pluginPayload.runs?.[0]?.end_reason, 150_000);
		assert.equal(first.pluginPayload.runs[0].end_reason, 'completed');
		assert.equal(first.status, 'in_progress'); // 済みにするのは人
		assert.equal(w.lines('judged'), 1);
		// 次の周: 人の権限が要る作業は、カードで聞く
		const cards = async () => (await w.screen('/v1/control/cards')).body.cards.filter((each) => JSON.stringify(each).includes('オートループ [Cc]'));
		const card = await until('カードが出る', async () => (await cards())[0], 90_000);
		assert.equal(second.status, 'open');
		assert.equal((await w.human(`/v1/control/cards/${card.id}/answer`, { answer: '承認' })).status, 403); // 持ち主の画面からだけ
		const answered = await w.screen(`/v1/control/cards/${card.id}/answer`, { answer: '承認: 試験のデータだけ' });
		assert.equal(answered.status, 201, JSON.stringify(answered.body));
		await until('2 つ目が終わる', () => second.pluginPayload.runs?.[0]?.end_reason, 180_000);
		assert.equal(second.pluginPayload.runs[0].end_reason, 'completed');
		assert.ok(w.read('worked').includes('試験のデータだけ'));
		const seen = await until('管制に、結果が 2 つ残る', () => {
			const db = new DatabaseSync(w.file('db/cc.db'), { readOnly: true });
			try { const rows = db.prepare('SELECT * FROM nexus_loop_claims').all(); return rows.filter((row) => JSON.stringify(row).includes('completed')).length === 2 && rows; } finally { db.close(); }
		}, 60_000);
		assert.ok(!JSON.stringify(seen).includes('画面の文字')); // 題は管制に残らない
		assert.equal(readdirSync(w.file('loop-work')).length, 2);
		for (const secret of [w.worker_tokens[kWorker], w.tokens[kSite]]) assert.ok(!(w.read('nexus-loop.log') + w.read('worker.log') + w.read('control.log')).includes(secret));
		return '認めるまで何も始まらない。認めると 1 件目が点検・受け取り・走行・結果まで進み、次の周は持ち主がカードで認めてから始まる。題は管制に残らない';
	},
	// どれか 1 つでも切なら、何も始まらない
	async loop_off(w) {
		await w.open_loop({ flags: false, loopSite: null });
		w.actio.add('画面の文字を直す', '設定画面の文字を直す', '2026-12-01T00:00:00.000Z');
		assert.equal(await w.nexus_loop(false).gone, 0); // Nexus の側が切: 用意もせずに終わる
		assert.deepEqual(readdirSync(w.file('loop-store')), []);
		const say = async (op, params = {}) => { const { status, body } = await ask_worker(w.file('worker.sock'), { call: 'loop', body: JSON.stringify({ contract: 'cc-loop/1', op, params }) }); return [status, body.error]; };
		assert.deepEqual(await say('status'), [403, 'loop_not_allowed']); // 任せていないワーカー
		let loop = w.nexus_loop();
		await sleep(25_000);
		await w.stop(loop);
		w.nothing_started();
		assert.equal((await w.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {})).status, 200);
		await w.stop(w.worker);
		await w.issue(kWorker, [kSite], { loopSite: kSite });
		await w.open_worker();
		await until('ワーカーが管制に届く', async () => (await say('status'))[0] === 503);
		for (const op of ['status', 'claim', 'results', 'settings', 'cards', 'answers', 'ack']) assert.deepEqual(await say(op), [503, 'nexus_loop_disabled']); // 管制の旗が切
		loop = w.nexus_loop();
		await sleep(25_000);
		await w.stop(loop);
		w.nothing_started();
		return 'Nexus が切・任せていないワーカー・管制の旗が切の、どれでも何も始まらない';
	},
	// 旗も許しも入だが、持ち主の設定が OFF
	async loop_owner_off(w) {
		await w.open_loop({ mine: false });
		w.actio.add('画面の文字を直す', '設定画面の文字を直す', '2026-12-01T00:00:00.000Z');
		w.nexus_loop();
		await until('状況だけが届く', async () => { const seen = await w.human_reads('/v1/admin/auto-loop'); return JSON.stringify(seen.body).includes(kSite); }, 60_000);
		await sleep(22_000);
		w.nothing_started();
		return '持ち主の設定が OFF の間は、状況だけが届き、Actio も AI も使わない';
	},
});

if (kGate && options['nexus-loop-api'] && options.asker) Object.assign(scenarios, {
	// 組織の鍵の道: Web・画像・決まった形・断り・鍵の誤り
	async think_api(w) {
		await w.open_thinking();
		await w.nexus_think_api();
		const one = await w.answered('one', '問い: ひみつの話');
		assert.deepEqual([one.outcome, one.text, one.model], ['answered', '組織の答え', 'claude-e2e-api-1']);
		assert.deepEqual([w.api.calls[0].path, w.api.calls[0].key, w.api.calls[0].body.tools], ['/v1/messages', 'test-secret-key', undefined]);
		const png = randomBytes(700_000).toString('base64'); // 分けて運ぶ大きさ
		const shaped = await w.answered('shaped', '形のある問い', { png, schema: { type: 'object', properties: { ok: { type: 'boolean' } }, required: ['ok'], additionalProperties: false } });
		assert.deepEqual([shaped.structured, JSON.parse(shaped.text)], [true, { ok: true }]);
		assert.deepEqual(w.api.calls[1].body.messages[0].content[0], { type: 'image', source: { type: 'base64', media_type: 'image/png', data: png } });
		// Web の要る仕事も受ける。読んだ本文が、機能まで届く
		const web = await w.answered('web', '調べもの', { webFetchUses: 1 });
		assert.deepEqual([web.outcome, web.pages], ['answered', [{ url: 'https://a.example/', title: '題', text: '読んだ本文' }]]);
		assert.deepEqual(w.api.calls[2].body.tools.map((tool) => tool.name), ['web_fetch']);
		assert.equal(w.api.calls.length, 4); // 続きを 1 回頼んだ
		assert.deepEqual(JSON.parse(w.works().web.usage), { input_tokens: 20, output_tokens: 4, web_fetch_requests: 1 });
		assert.equal((await w.answered('refused', '断る問い')).outcome, 'refused');
		// 返事を失っても、二度目は払わない
		for (const op of ['next', 'part', 'finish']) w.near.drop.set(`think ${op}`, 1);
		assert.equal((await w.answered('lost', '問い')).outcome, 'answered');
		assert.equal(w.api.calls.length, 6);
		// 鍵の誤りは「使えない」で返し、次の仕事を受けない
		const bad = await w.answered('bad', '鍵が違う');
		assert.deepEqual([bad.outcome, bad.reason], ['unavailable', 'http_401:authentication_error']);
		assert.equal(await w.ask('later', '問い'), null);
		await sleep(8000);
		assert.deepEqual([w.works().later.state, w.api.calls.length, w.lines('thought')], ['waiting', 7, 0]); // CLI は 1 度も動かない
		const kept = ['worker.log', 'control.log', 'nexus-think.log', 'think.json'].map((name) => w.read(name)).join() + ['worker.db', 'think-store/nexus.db', 'db/cc.db'].map((name) => readFileSync(w.file(name)).toString()).join();
		for (const secret of ['ひみつの話', '組織の答え', '読んだ本文', 'test-secret-key']) assert.ok(!kept.includes(secret), secret);
		return '組織の鍵の道: 画像・決まった形・Web で読んだ本文が機能まで届き、返事を失っても払うのは 1 回。鍵の誤りは「使えない」で返り、次を受けない。鍵も本文も残らない';
	},
});

const kSummaryPage = 'a'.repeat(32);
const kArticlePage = 'b'.repeat(32);
const kPages = { [kSummaryPage]: { title: 'AIまとめ（企画案・提案・仕様）', text: 'クリックでコインが増える。\nコインは画面の上に出す。' }, [kArticlePage]: { title: '描画の記事', text: 'まとめて描くと、描画の回数が減る。\n回数は 100 から 10 になった。' } };
const kPlaces = [
	{ id: '200000000000000001', type: 4, name: 'Clicker', parent_id: null }, { id: '200000000000000002', type: 0, name: '企画相談', parent_id: '200000000000000001' },
	{ id: '200000000000000004', type: 0, name: 'ai通知', parent_id: '200000000000000001' }, { id: '200000000000000005', type: 0, name: 'デイリーゴール', parent_id: null },
];
const kTeam = [
	`INSERT INTO teams(id,name,slug,discord_category_id,created_at,updated_at) VALUES ('team_a','Clicker','clicker','200000000000000001',1,1)`,
	`INSERT INTO team_surfaces(team_id,surface,channel_id) VALUES ('team_a','企画相談','200000000000000002'),('team_a','AI通知','200000000000000004')`,
	`INSERT OR REPLACE INTO discord_config(key,value) VALUES ('team_discussion_notion_pages','{"team_a":"${kSummaryPage}"}')`,
];
// 頼みの文を見て、機能ごとの決まった答えを返す偽の AI
function think_features({ asked, body, said, text }) {
	const shape = (value) => said(text(JSON.stringify(value)));
	if (asked.startsWith('チーム相談の投稿が')) return said(text(asked.split('\n').at(-1).includes('？') ? 'human' : 'none'));
	if (asked.startsWith('チーム相談の問いかけ')) return shape({ answer: 'コインが増えます。', excerpts: [{ pageId: kSummaryPage, text: 'クリックでコインが増える。' }], opinion: null, references: [] });
	if (asked.includes('チーム相談のファシリテーター')) return shape({ has_diff: true, summary: '色は青に決まりました。', current_summary: '色は青。' });
	if (asked.startsWith('次の Discord 投稿は')) {
		const goal = 'タイトル画面を仕上げる';
		const accept = 'タイトル画面が出る';
		return shape({ project: 'Cc', goalText: goal, acceptance: [accept], permissions: { merge: false, test: false, service: false, deploy: false }, actioTaskIds: [], quotes: [{ field: 'project', quote: 'Cc' }, { field: 'goalText', quote: goal }, { field: 'acceptance.0', quote: accept }] });
	}
	if (asked.startsWith('あなたはその日の作業目標')) return shape({ verdict: 'on_track', reason: '画面の commit がある', acceptance: [{ index: 0, outlook: 'reached', refs: [asked.match(/commit:[0-9a-f]{40}/)?.[0] ?? 'commit:none'] }] });
	if (asked.startsWith('記事の主張について')) {
		// 向きごとに別の資料を、Web 取得で本当に読んだことにする
		const url = asked.includes('反例') ? 'https://source.example/2' : 'https://source.example/1';
		const page = asked.includes('反例') ? '小さい画面では差が無い。' : '測定では、描画の回数が 100 から 10 に減った。';
		const shown = { type: 'web_fetch_result', url, content: { type: 'document', title: '資料', source: { type: 'text', media_type: 'text/plain', data: page } } };
		return said([{ type: 'server_tool_use', id: 's1', name: 'web_fetch', input: { url } }, { type: 'web_fetch_tool_result', tool_use_id: 's1', content: shown }, ...text(JSON.stringify({ notes: '控え', sources: [{ url, title: '資料', text: page }] }))], 'end_turn', { server_tool_use: { web_fetch_requests: 1 } });
	}
	if (asked.startsWith('記事を評価基準に沿って')) {
		return shape({ summary: 'まとめて描く話', intent: '目的', audience: '開発者', difficulty: '中', conditions: '条件', category: '開発', tags: ['描画'], verdict: '採用候補', rationale: '裏付けがある', comparison: '無し', counterexamples: '小さい画面', effect: '改善量の主張なし',
			claims: [{ statement: '回数が減る', articleQuote: '描画の回数が減る', sourceUrl: 'https://source.example/1', sourceQuote: '100 から 10 に減った' }], steps: [], technical: false, measurements: [] });
	}
	if (asked.includes('Unity 最適化')) return shape({ summary: 'まとめて描くと速くなります。', roles: [], sources: [1] });
	return [500, { type: 'error', error: { type: 'api_error', message: `知らない頼み ${asked.slice(0, 200)} ${Object.keys(body)}` } }];
}

if (kGate && options['nexus-loop-api']) Object.assign(scenarios, {
	// 議論: 質問への返事と、静かになった議論のまとめ。Notion はワーカーが読む
	async feature_discussion(w) {
		await w.open_features({ CONCORDIA_TEAM_DISCUSSION: '1', CONCORDIA_TEAM_DISCUSSION_REPLY: '1' }, kTeam);
		await until('Discord につながる', () => w.products.gateway);
		w.products.post('200000000000000002', 'クリックの効果を教えてもらえますか？');
		await until('環境がつながるのを待つ', () => w.rows(`SELECT 1 FROM thinking_works WHERE work_key LIKE 'question:%'`).length === 1);
		assert.deepEqual(w.written('discord', 'send'), []); // まだ何も書かない
		await w.nexus_think_api(think_features);
		const reply = await until('返事が付く', () => w.written('discord', 'send').find((each) => each.channel === '200000000000000002'));
		assert.match(reply.body.content, /^コインが増えます。\n\nNotion の該当箇所\nAIまとめ（企画案・提案・仕様）\nクリックでコインが増える。/);
		assert.deepEqual([...new Set(w.products.notion_calls.map((each) => each.token))], ['Bearer ntn-discussion']);
		// 1 時間前に静かになった議論は、上げ直して読み直した後にまとめる
		w.products.post('200000000000000002', '色は青にしましょう。', { at: Date.now() - 3_600_000 * 2, live: false });
		w.products.history = w.products.history.slice(-1);
		await w.stop(w.control);
		w.sql(['DELETE FROM team_discussion_messages']);
		await w.open_control();
		const notice = await until('まとめが AI通知 に出る', () => w.written('discord', 'send').find((each) => each.channel === '200000000000000004'), 60_000);
		assert.ok(JSON.stringify(notice.body).includes('色は青に決まりました。'));
		const log = w.read('control.log') + w.read('worker.log');
		for (const secret of ['ntn-discussion', 'クリックでコイン', '色は青', w.worker_tokens[kWorker]]) assert.ok(!log.includes(secret), secret);
		return '質問への返事は、分類・Notion の読み取り・下書きの順に環境で進み、引用を確かめて 1 度だけ送る。静かになった議論のまとめも AI通知 に届く';
	},
	// ナレッジ: Slack で受けた Notion の記事を、ワーカーが読み、Web の裏付けと評価を環境で行う。検索は、資料を先に返してまとめを後から足す
	async feature_knowledge(w) {
		await w.open_features({ CONCORDIA_KNOWLEDGE_FLOW: '1', CONCORDIA_KNOWLEDGE_SEARCH: '1', CC_KNOWLEDGE_SLACK_SCOPES: 'T1/C00000002' }, [
			`INSERT INTO knowledge_flow_settings(name,value) VALUES ('auto_receive','1')`,
			'CREATE TABLE IF NOT EXISTS notion_map_pages(page_id TEXT PRIMARY KEY,root_id TEXT,title TEXT,url TEXT,path TEXT,depth INTEGER,summary TEXT,keywords TEXT,fetched_at INTEGER)',
			`INSERT INTO notion_map_pages(page_id,root_id,title,url,path,depth,summary,keywords,fetched_at) VALUES ('p1','r','Unity 最適化の手引き','https://www.notion.so/p1','開発/Unity',1,'描画の負荷を減らす','["Unity","最適化"]',1)`,
		]);
		await until('Slack につながる', () => w.products.slack);
		const article = () => w.rows('SELECT a.state, j.error, j.attempts, j.report FROM knowledge_flow_articles a JOIN knowledge_flow_jobs j ON j.article_id=a.id')[0];
		w.products.slack_event({ type: 'message', channel: 'C00000002', user: 'U1', ts: '1.000001', text: `<https://www.notion.so/article-${kArticlePage}>` });
		await until('Web の要る段で、環境の空きを待つ', () => article()?.error?.includes('環境の空きを待っています'));
		assert.deepEqual([article().state, article().attempts], ['open', 0]);
		w.products.slack_event({ type: 'function_executed', function: { callback_id: 'knowledge_search' }, function_execution_id: 'Fx1', user_id: 'U1', inputs: { channel_id: 'C00000003', query: 'Unity 最適化' } });
		const posts = () => w.written('slack', 'chat.postMessage').filter((each) => each.body.channel === 'C00000003');
		await until('見つかった資料が先に返る', () => posts().length === 2);
		assert.match(posts()[1].body.text, /見つかった資料:\n1\. .*まとめは、できしだいここに続けます。$/s);
		await w.nexus_think_api(think_features);
		await until('まとめが後から付く', () => posts().some((each) => each.body.text.includes('まとめて描くと速くなります。')));
		assert.equal(w.written('slack', 'functions.completeSuccess').length, 1);
		await until('記事が人の確認待ちになる', () => article().state === 'review', 60_000);
		const report = JSON.parse(article().report);
		assert.equal(report.evaluation.verdict, '採用候補'); // 引用が、記事とワーカーが読んだ資料の両方にある
		assert.deepEqual(report.evidence.map((each) => each.url), ['https://source.example/1', 'https://source.example/2']);
		assert.deepEqual([...new Set(w.products.notion_calls.map((each) => each.token))], ['Bearer ntn-knowledge']);
		assert.equal([...w.actio.tasks.values()][0].status, 'in_progress');
		const usage = await call(w.ports.control, 'GET', '/v1/admin/budgets/org/anthropic', { headers: { 'x-concordia-admin-token': w.admin } });
		assert.ok(JSON.stringify(usage.body).includes('"settled"'));
		const kept = ['worker.log', 'control.log', 'nexus-think.log'].map((name) => w.read(name)).join() + ['worker.db', 'think-store/nexus.db'].map((name) => readFileSync(w.file(name)).toString()).join();
		for (const secret of ['ntn-knowledge', '描画の回数', 'まとめて描く', 'test-secret-key']) assert.ok(!kept.includes(secret), secret);
		return 'Slack の記事を、ワーカーが Notion から読み、Web の裏付け 2 回と評価を経て、人の確認待ちになる。検索は資料が先に返り、まとめが後から付く';
	},
	// デイリーゴール: 投稿の読み取り、git の証跡、判定
	async feature_goals(w) {
		await w.open_features({ CONCORDIA_DAILY_GOALS: '1' }, [`INSERT OR REPLACE INTO discord_config(key,value) VALUES ('daily_goal_channel_id','200000000000000005')`,
			`INSERT INTO staff_members(platform,platform_user_id,role,first_seen_at,last_seen_at,updated_at) VALUES ('discord','300000000000000001','manager',1,1,1)`]);
		await until('Discord につながる', () => w.products.gateway);
		const nexus = await w.nexus_think_api(think_features);
		w.products.post('200000000000000005', 'Cc: 今日はタイトル画面を仕上げるつもり。タイトル画面が出るところまで。');
		const goal = await until('ゴールが登録される', () => w.rows('SELECT id, goal_text FROM daily_goals')[0]);
		assert.equal(goal.goal_text, 'タイトル画面を仕上げる');
		// 登録を 2 時間前にして、確認の時刻を過ぎさせる
		await w.stop(w.control);
		w.sql([`UPDATE daily_goals SET confirmed_at=confirmed_at-7200000`]);
		await w.open_control();
		const checked = await until('確認が残る', () => w.rows(`SELECT evidence, judgment FROM daily_goal_checkpoints`)[0], 60_000);
		assert.ok(checked.evidence.includes('タイトル画面を足した'), checked.evidence);
		assert.ok(!JSON.parse(checked.evidence).unavailable.includes('git'));
		assert.equal(JSON.parse(checked.judgment).verdict, 'on_track');
		assert.ok(w.works_of('daily_goal_git').every((row) => row.read_kind === 'git-log' && row.worker === kWorker));
		assert.ok(!w.read('worker.log').includes('タイトル画面') && !w.read('worker.log').includes(w.file('repo')));
		await w.stop(nexus);
		return '投稿から読み取ったゴールが登録され、確認の時刻に、ワーカーが読んだ git の記録と一緒に判定が残る';
	},
});

if (kGate && options['nexus-loop'] && options.asker) Object.assign(scenarios, {
	// 頼む → 台帳 → ワーカー → Nexus → (偽の) Claude Code → 答えが台帳に入り、機能に 1 度だけ渡る
	async think(w) {
		await w.open_thinking();
		w.nexus_think();
		const one = await w.answered('one', '問い: ひみつの話');
		assert.deepEqual([one.outcome, one.text, one.model], ['answered', '偽の答え', 'claude-e2e-1']);
		assert.deepEqual([w.works().one.state, w.works().one.worker, w.works().one.input, w.works().one.reply], ['closed', kWorker, null, null]); // 渡した後は本文を残さない
		assert.deepEqual(JSON.parse(w.works().one.usage), { input_tokens: 10, output_tokens: 2 });
		const shaped = await w.answered('shaped', '形のある問い', { schema: { type: 'object', properties: { ok: { type: 'boolean' } }, required: ['ok'], additionalProperties: false } });
		assert.deepEqual([shaped.structured, JSON.parse(shaped.text)], [true, { ok: true }]);
		// 1 回の通信に収まらない入力は、分けて運ぶ
		const long = 'あ'.repeat(500_000);
		assert.equal((await w.answered('long', long)).outcome, 'answered');
		const files = readdirSync(w.dir).filter((name) => name.startsWith('asked.'));
		assert.equal(files.filter((name) => w.read(name).includes(long)).length, 1);
		// 返事を失っても、二度目は動かさない
		assert.equal(w.lines('thought'), 3);
		for (const op of ['next', 'part', 'finish']) w.near.drop.set(`think ${op}`, 1);
		assert.equal((await w.answered('lost', '問い')).outcome, 'answered');
		assert.deepEqual([...w.near.drop.values()], [0, 0, 0]);
		assert.equal(w.lines('thought'), 4);
		await until('送り直しを、受け取り済みと答える', () => w.near.seen.some((each) => each.call === 'think' && each.body.includes('duplicate')));
		// 個人の契約の Nexus は、Web の要る仕事を受けない。後ろの仕事は先に進む
		assert.equal(await w.ask('web', '調べもの', { webFetchUses: 1 }), null);
		assert.equal((await w.answered('after', '問い')).outcome, 'answered');
		assert.equal(w.works().web.state, 'waiting');
		const kept = ['worker.log', 'control.log', 'nexus-think.log'].map((name) => w.read(name)).join() + ['worker.db', 'think-store/nexus.db'].map((name) => readFileSync(w.file(name)).toString()).join();
		for (const secret of ['ひみつの話', '偽の答え', w.worker_tokens[kWorker]]) assert.ok(!kept.includes(secret));
		return '答えが機能に 1 度だけ渡り、使った数とモデルが残る。分けて運ぶ長い入力も、返事を失った時も、動くのは 1 回。Web の要る仕事は待つ。本文はどこにも残らない';
	},
	// 途中で落ちた・要らなくなった・トークンを取り消した
	async think_cut(w) {
		await w.open_thinking();
		let nexus = w.nexus_think();
		const began = (n) => until(`${n} 回目を考え始める`, () => w.lines('thought') === n);
		const pid = () => Number(w.read('thought').trim().split('\n').at(-1));
		const over = { aheadMs: 7 * 60_000 }; // 仕事の上限 1 分と、待つ 5 分を過ぎた時計
		await w.ask('killed', '答えるまで 40 秒');
		await began(1);
		await w.stop(nexus, 'SIGKILL');
		try { process.kill(pid(), 'SIGKILL'); } catch { /* もう居ない */ }
		nexus = w.nexus_think();
		assert.equal((await w.answered('next', '問い')).outcome, 'answered'); // 上がり直した後、次の仕事へ進む
		assert.equal(w.lines('thought'), 2);
		assert.equal(await w.ask('killed', '答えるまで 40 秒'), null); // 動かしたか分からない間は、待つ
		const lost = await w.ask('killed', '答えるまで 40 秒', over);
		assert.deepEqual([lost.outcome, lost.reason], ['failed', 'unknown']);
		// トークンを取り消すと、答えは届かない。任せ直すと、もう 1 度考えずに届く
		await w.ask('revoked', '答えるまで 6 秒');
		await began(3);
		assert.equal((await w.screen(`/v1/admin/worker-tokens/${kWorker}/revoke`, {})).status, 200);
		await sleep(12_000);
		assert.equal(await w.ask('revoked', '答えるまで 6 秒'), null);
		assert.equal(w.works().revoked.state, 'running');
		assert.equal(await w.ask('later', '問い'), null);
		await sleep(3000);
		assert.equal(w.works().later.state, 'waiting');
		await w.trust({ thinking: true });
		assert.equal((await w.answered('revoked', '答えるまで 6 秒', {}, 90_000)).outcome, 'answered');
		assert.equal((await w.answered('later', '問い', {}, 90_000)).outcome, 'answered');
		assert.equal(w.lines('thought'), 4);
		// 終わった仕事は、次の知らせ (1 分ごと) で考えるのをやめる
		await w.ask('ended', '答えるまで 300 秒', { timeoutMs: 600_000 });
		await began(5);
		assert.equal((await w.ask('ended', '答えるまで 300 秒', { aheadMs: 16 * 60_000 })).reason, 'unknown');
		assert.ok(alive(pid()));
		await until('考えるのをやめる', () => !alive(pid()), 80_000);
		assert.equal((await w.answered('last', '問い')).outcome, 'answered');
		assert.equal(w.lines('thought'), 6);
		return '途中で落ちた仕事は二度と動かさず、管制が unknown で終える。取り消したトークンでは答えも次の仕事も通らず、任せ直すと考え直さずに届く。終わった仕事は 1 分ほどで考えるのをやめる';
	},
	// どれか 1 つでも切なら、考える仕事は渡らない
	async think_off(w) {
		await w.open_thinking({ flag: false });
		const next = async () => { const { status, body } = await ask_worker(w.file('worker.sock'), { call: 'think', body: JSON.stringify({ op: 'next', claim: 'a'.repeat(40) }) }); return [status, body.error]; };
		assert.equal(await w.nexus_think(false).gone, 0); // Nexus の側が切
		assert.deepEqual(readdirSync(w.file('think-store')), []);
		assert.equal(await w.ask('one', '問い'), null);
		assert.deepEqual(await next(), [503, 'thinking_not_open']); // 管制の旗が切
		let nexus = w.nexus_think();
		await until('断られて間を空ける', () => w.near.count('think') > 0);
		await sleep(4000);
		await w.stop(nexus);
		w.more.control = { CONCORDIA_DELEGATED_THINKING: '1' };
		await w.restart_control();
		await w.trust({});
		assert.deepEqual(await next(), [403, 'thinking_not_allowed']); // 任せていないワーカー
		const before = w.near.count('think');
		nexus = w.nexus_think();
		await until('断られて間を空ける', () => w.near.count('think') > before);
		await sleep(4000);
		assert.deepEqual([w.works().one.state, w.lines('thought')], ['waiting', 0]);
		return 'Nexus が切・管制の旗が切・任せていないワーカーの、どれでも何も考えない';
	},
});

const names = options.only ? options.only.split(',') : Object.keys(scenarios).filter((name) => (options.slow || name !== 'runner_killed') && (options.cli || name !== 'by_terminal'));
const results = await Promise.all(names.map(async (name) => {
	const world = new World(name);
	const began = Date.now();
	let failed;
	let said;
	try {
		await world.open();
		said = await scenarios[name](world);
	} catch (error) {
		failed = error;
	}
	await world.close(failed).catch((error) => { failed ??= error; });
	const time = `${Math.round((Date.now() - began) / 1000)} 秒`;
	console.log(failed ? `not ok - ${name} (${time})\n  ${failed.stack}\n  記録: ${world.dir}` : `ok - ${name} (${time}): ${said}`);
	return !failed;
}));
console.log(`# scenarios ${results.length} fail ${results.filter((ok) => !ok).length}`);
process.exitCode = results.every(Boolean) ? 0 : 1;
