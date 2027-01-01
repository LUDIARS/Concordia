// Domain: ana-engine
// 外のエージェント (dots) の Nexus が Cc へ張った接続で記事の仕事を受け、返し、人が決めるまでの通しの試験
// (spec/feature/ana-workflow-live.md §10、federation-task-assignment.md)。手で動かす。CTest には入れていない。
//
//   node native/tests/e2e/agent_article.mjs --concordia <concordia> [--keep]
//
// 本物: Cc (concordia)、拠点の登録と連合の WebSocket の口、配るワークフロー (native/examples/workflows/officina-article.json)。
// 偽物: dots の Nexus (空きを申告し、決めた返事を返すだけ。AI は動かない) と、人が画面へ入るときの Cernere。同じ PC の 127.0.0.1 だけを使い、TLS は通さない (本番では手前の入り口が持つ)。
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdirSync, mkdtempSync, openSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { FakeCernere, free_port, kPublicHost } from './cernere.mjs';

const options = {};
for (let i = 2; i < process.argv.length; ++i) {
	const name = process.argv[i].replace(/^--/, '');
	options[name] = name === 'keep' ? true : process.argv[++i];
}
assert.ok(options.concordia, '--concordia が要る');

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
async function until(what, check, ms = 40_000) {
	for (const end = Date.now() + ms; Date.now() < end; await sleep(100)) {
		const value = await check();
		if (value) return value;
	}
	throw new Error(`時間切れ: ${what}`);
}

const dir = mkdtempSync(join(tmpdir(), 'agent-article-'));
const file = (name) => join(dir, name);
const ports = { control: await free_port(), link: await free_port() };
const admin = randomBytes(24).toString('hex');
const box = randomBytes(32).toString('base64');
const cernere = new FakeCernere();
let cookie;

// 画面から、入った人として送る。anyone なら名乗らず、admin なら管理トークンで
function ask(method, path, { as = 'person', body, headers = {} } = {}) {
	return new Promise((done, fail) => {
		const text = body === undefined ? undefined : JSON.stringify(body);
		const all = {
			...(text === undefined ? {} : { 'content-type': 'application/json', 'content-length': Buffer.byteLength(text) }),
			...(as === 'admin' ? { 'x-concordia-admin-token': admin } : { host: kPublicHost, ...(method === 'GET' ? {} : { origin: `https://${kPublicHost}`, 'sec-fetch-site': 'same-origin' }) }),
			...(as === 'person' && cookie ? { cookie } : {}), ...headers,
		};
		http.request({ host: '127.0.0.1', port: ports.control, agent: false, method, path, headers: all }, async (answer) => {
			const said = Buffer.concat(await answer.toArray()).toString();
			let read = said;
			try { read = JSON.parse(said); } catch { /* 画面は JSON ではない */ }
			done({ status: answer.statusCode, body: read, cookie: answer.headers['set-cookie']?.[0]?.split(';')[0] });
		}).on('error', fail).end(text);
	});
}

let child;
async function open_control() {
	const log = openSync(file('control.log'), 'a');
	// 環境は渡した物だけ。この PC の鍵や設定を持ち込まない
	child = spawn(resolve(options.concordia), [], { cwd: dir, stdio: ['ignore', log, log], env: {
		PATH: '/usr/bin:/bin', HOME: dir, LANG: 'C.UTF-8',
		CONCORDIA_MODE: 'org', ...cernere.control_env(), CONCORDIA_PORT: String(ports.control), CONCORDIA_DB_PATH: file('cc.db'), CONCORDIA_DB_CREATE: '1',
		CONCORDIA_SECRET_KEY: box, CONCORDIA_ADMIN_TOKEN: admin, CONCORDIA_ADMIN_SETTINGS: '1',
		CONCORDIA_ANA: '1', CONCORDIA_ANA_TENANT: 'e2e', CONCORDIA_ANA_CONFIG: file('ana/ana.json'), CONCORDIA_ANA_DB_PATH: file('ana.db'),
		CONCORDIA_FEDERATION_LISTEN: '1', CONCORDIA_FEDERATION_LISTEN_PORT: String(ports.link),
	} });
	child.gone = new Promise((done) => child.once('exit', done));
	await until('Cc が始まる', async () => {
		if (child.exitCode !== null) throw new Error(`Cc が止まった\n${readFileSync(file('control.log'), 'utf8')}`);
		return (await ask('GET', '/health', { as: 'admin' }).catch(() => null))?.status === 200;
	});
}
async function crash() {
	child.kill('SIGKILL');
	await child.gone;
}

// 偽の Nexus の接続 1 本。来たフレームは種類ごとにためる
class Link {
	constructor(site, token) {
		this.frames = [];
		this.socket = new WebSocket(`ws://127.0.0.1:${ports.link}/federation/ws`);
		this.closed = new Promise((done) => this.socket.addEventListener('close', done));
		this.socket.addEventListener('message', (event) => this.frames.push(JSON.parse(event.data)));
		this.socket.addEventListener('error', () => {});
		this.opened = new Promise((done) => this.socket.addEventListener('open', done)).then(() => this.send({ type: 'hello', site_id: site, token, site_version: 'e2e' }));
	}
	send(frame) { this.socket.send(JSON.stringify({ v: 1, ...frame })); }
	take(type, ms = 20_000) {
		return until(`${type} が届く`, () => {
			const at = this.frames.findIndex((each) => each.type === type);
			return at >= 0 && this.frames.splice(at, 1)[0];
		}, ms);
	}
	async ready() { await this.opened; return this.take('welcome'); }
	claim(capacity = 1) {
		this.send({ type: 'task-claim', request_id: `c-${randomBytes(4).toString('hex')}`, capacity, capabilities: { runner_kind: 'personal', providers: ['dots'], projects: ['officina'], contracts: ['subscription'], data_class_max: 'internal' } });
	}
	async assigned() {
		for (;;) {
			const frame = await this.take('task-assign');
			if (frame.assignments.length) return frame.assignments[0];
		}
	}
	async finish(task, summary, outcome = 'done') {
		this.send({ type: 'task-result', assignment_id: task.assignment_id, outcome, summary });
		const { accepted, reason } = await this.take('task-result-ack');
		return accepted ? reason ?? 'accepted' : `refused:${reason}`;
	}
	async close() { this.socket.close(); await this.closed; }
}

const sheet = JSON.parse(readFileSync(new URL('../../examples/workflows/officina-article.json', import.meta.url), 'utf8'));
mkdirSync(file('ana'));
let failed = true;
try {
	await cernere.open();
	const person = cernere.user_id();
	writeFileSync(file('ana/ana.json'), JSON.stringify({
		publicHost: true, roles: [{ person, roles: ['operator', 'reviewer', 'workflow-editor', 'workflow-publisher'], projects: ['officina'] }],
		workflows: { projects: ['officina'] }, providers: { agentTasks: { projects: ['officina'], agents: ['dots'], maxPerDay: 6, unattended: true, owner: person } },
	}));
	await open_control();
	cookie = (await ask('GET', '/v1/ana/workflows', { headers: { 'cf-access-jwt-assertion': await cernere.assertion() } })).cookie;
	assert.ok(cookie, '人が Cernere で入る');
	const site = await ask('POST', '/v1/federation/sites', { as: 'admin', body: { site_id: 'dots-cloud', name: 'dots の Nexus' } });
	assert.ok([200, 201].includes(site.status), JSON.stringify(site.body));
	const token = site.body.token;
	assert.ok(token);

	// 札の合わない相手には、仕事を見せない
	const stranger = new Link('dots-cloud', 'wrong');
	assert.equal((await stranger.opened.then(() => stranger.take('error'))).code, 'auth_failed');
	await stranger.closed;

	let nexus = new Link('dots-cloud', token);
	await nexus.ready();
	nexus.claim(0);
	console.log('ok 登録した Nexus だけがつながる。はじめは受け入れを止めたまま');

	// 配る定義を取り込み、人が動かせる版にして、1 件始める
	const made = await ask('POST', '/v1/ana/workflows', { body: { project: 'officina', ...sheet } });
	assert.equal(made.status, 200, JSON.stringify(made.body));
	const uid = made.body.workflow.uid;
	const active = await ask('POST', `/v1/ana/workflows/${uid}/activate`, { body: { rev: made.body.version.rev, digest: made.body.version.digest } });
	assert.equal(active.status, 200, JSON.stringify(active.body));
	assert.equal(active.body.workflow.startable, true, JSON.stringify(active.body.workflow));
	assert.deepEqual(active.body.workflow.notices, []);
	assert.deepEqual(active.body.workflow.steps.map((each) => each.agent ?? each.role), ['dots', 'dots', 'reviewer', 'reviewer', 'reviewer']);
	const begun = await ask('POST', '/v1/ana/runs', { body: { project: 'officina', flow: uid, flowDigest: active.body.workflow.activeDigest, startKey: 'e2e-1', title: 'Officina更新の記事', inputs: { since: 'a'.repeat(40) } } });
	assert.ok([200, 201].includes(begun.status), JSON.stringify(begun.body));
	const run = begun.body.run.id;
	const view = async () => (await ask('GET', `/v1/ana/runs/${run}`)).body;
	const said = (words) => until(words, async () => (await view()).kicks.at(-1)?.agentSummary?.includes(words));
	const ledger = async () => (await ask('GET', '/v1/federation/tasks', { as: 'admin' })).body.tasks;

	await said('空きが無い');
	await sleep(1500);
	assert.ok(nexus.frames.every((each) => each.type !== 'task-assign' || each.assignments.length === 0), '受け入れを止めている間は渡らない');
	console.log('ok 受け入れを止めている間は待ち、画面に訳が出る');

	nexus.claim();
	const collect = await nexus.assigned();
	assert.ok(collect.brief.startsWith('Officina更新の記事の材料を集める\n'));
	assert.ok(collect.brief.endsWith('a'.repeat(40)));
	assert.deepEqual([collect.stage, collect.provider, collect.project, collect.untrusted_input, collect.contract], ['work', 'dots', 'officina', false, 'subscription']);
	nexus.send({ type: 'task-heartbeat', assignment_ids: [collect.assignment_id] });
	assert.ok((await nexus.take('task-lease')).leases[0].lease_expires_at);
	await said('進めている');

	// 仕事の途中で Cc が落ちる。Nexus は仕事を続け、つなぎ直して返す。同じ仕事は、もう一度渡らない
	await crash();
	await nexus.closed;
	await open_control();
	nexus = new Link('dots-cloud', token);
	await nexus.ready();
	nexus.claim();
	nexus.send({ type: 'task-heartbeat', assignment_ids: [collect.assignment_id] });
	assert.ok((await nexus.take('task-lease')).leases[0].lease_expires_at, '貸出は残っている');
	assert.deepEqual((await nexus.take('task-assign')).assignments, []);
	assert.equal((await ledger()).length, 1);
	const found = `範囲: ${'a'.repeat(40)} から ${'b'.repeat(40)}\n変更: 効果音のスキル`;
	assert.equal(await nexus.finish(collect, found), 'accepted');
	// 受け取りの答えを読む前に線が切れたつもりで、もう一度返す
	await nexus.close();
	nexus = new Link('dots-cloud', token);
	await nexus.ready();
	assert.equal(await nexus.finish(collect, found), 'duplicate');
	console.log('ok 途中で Cc が落ちても、つなぎ直して返せる。二度届いても 1 回として数える');

	nexus.claim();
	const write = await nexus.assigned();
	assert.ok(write.brief.startsWith('Officina更新の記事を書く\n'));
	assert.ok(write.brief.endsWith(found));
	const article = `音は式で鳴らす\n\n# 何が増えた？\n${'あ'.repeat(3700)}\n\n---\n音の数`;
	assert.ok(article.length <= 4000);
	assert.equal(await nexus.finish(write, article), 'accepted');

	const waiting = () => until('人の答えを待つ', async () => (await ask('GET', '/v1/ana/decisions')).body.decisions[0]);
	const first = await waiting();
	assert.equal(first.canAnswer, true);
	const shown = first.request.find((each) => each.replyOf);
	assert.equal((await ask('GET', `/v1/ana/runs/${run}/replies/${shown.replyOf}`, { as: 'admin' })).status, 404, '人と確かめていない相手には見せない');
	const read = await ask('GET', `/v1/ana/runs/${run}/replies/${shown.replyOf}`);
	assert.equal(read.body.text, article);
	assert.equal((await ask('POST', `/v1/ana/decisions/${first.id}`, { body: { rev: first.rev, choice: 'allow' } })).status, 200);
	const second = await until('公開したかを聞く', async () => { const next = await waiting(); return next.id !== first.id && next; });
	assert.equal(second.command, 'AIノートに置いて公開した');
	assert.equal((await ask('POST', `/v1/ana/decisions/${second.id}`, { body: { rev: second.rev, choice: 'allow' } })).status, 200);
	const ended = await until('終わる', async () => { const now = await view(); return now.run.finishedAt && now; });
	assert.equal(ended.run.status, 'completed', JSON.stringify(ended.run));
	const rows = await ledger();
	assert.deepEqual(rows.map((each) => each.state), ['done', 'done']);
	console.log('ok 人が記事を読んで決め、公開したと答えて終わった。頼んだのは 2 回だけ');

	// 札を取り消すと、つながらない
	assert.equal((await ask('POST', '/v1/federation/sites/dots-cloud/revoke', { as: 'admin', body: {} })).status, 200);
	await nexus.closed;
	const revoked = new Link('dots-cloud', token);
	await revoked.opened.then(() => revoked.take('error'));
	await revoked.closed;
	console.log('ok 札を取り消すと、接続が切れて、つなぎ直せない');

	const text = readFileSync(file('control.log'), 'utf8');
	for (const word of [token, admin, cookie.split('=')[1], '音は式で鳴らす', '効果音のスキル']) assert.ok(!text.includes(word), '記録に、残してはいけない文字がある');
	console.log('ok 記録に、札・鍵・記事の文は残らない');
	failed = false;
} finally {
	child?.kill('SIGKILL');
	if (cernere.server) await cernere.close();
	if (failed) console.error(`記録: ${dir}`);
	else if (!options.keep) rmSync(dir, { recursive: true, force: true });
}
