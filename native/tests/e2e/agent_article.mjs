// Domain: ana-engine
// 外のエージェント (dots) が公開の入り口から仕事を取りに来て、記事を返し、人が決めるまでの通しの試験
// (spec/feature/ana-workflow-live.md §10、agent-instructions-bridge.md「C++ 版の専用の口」)。手で動かす。CTest には入れていない。
//
//   node native/tests/e2e/agent_article.mjs --concordia <concordia> --nginx <nginx> [--keep]
//
// 本物: Cc (concordia)、nginx、入り口の設定のひな形 (native/deploy/agent-entrance.conf.in)、配るワークフロー (native/examples/workflows/officina-article.json)。
// 偽物: CloudFront (合言葉の見出しを足して TLS でつなぎ直すだけ)、dots (決めた返事を返すだけ。AI は動かない)。同じ PC の 127.0.0.1 だけを使う。openssl の命令が要る。
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdirSync, mkdtempSync, openSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { free_port } from './cernere.mjs';

const options = {};
for (let i = 2; i < process.argv.length; ++i) {
	const name = process.argv[i].replace(/^--/, '');
	options[name] = name === 'keep' ? true : process.argv[++i];
}
for (const name of ['concordia', 'nginx']) assert.ok(options[name], `--${name} が要る`);

const kHost = 'dots.e2e.example';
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
const children = [];
function start(label, command, args, env) {
	const log = openSync(file(`${label}.log`), 'a');
	// 環境は渡した物だけ。この PC の鍵や設定を持ち込まない
	const child = spawn(command, args, { cwd: dir, stdio: ['ignore', log, log], env: { PATH: '/usr/bin:/bin', HOME: dir, LANG: 'C.UTF-8', ...env } });
	child.gone = new Promise((done) => child.once('exit', (code, signal) => done(code ?? signal)));
	children.push(child);
	return child;
}

// 要求 1 つ。secure なら nginx へ TLS で、そうでなければ Cc の画面の口へ
function ask(target, method, path, { headers = {}, body } = {}) {
	return new Promise((done, fail) => {
		const text = body === undefined ? undefined : typeof body === 'string' ? body : JSON.stringify(body);
		const all = { ...(text === undefined ? {} : { 'content-type': 'application/json', 'content-length': Buffer.byteLength(text) }), ...headers };
		(target.secure ? https : http).request({ host: '127.0.0.1', port: target.port, servername: kHost, ca: target.ca, agent: false, method, path, headers: all }, async (answer) => {
			const said = Buffer.concat(await answer.toArray()).toString();
			let read = said;
			try { read = JSON.parse(said); } catch { /* nginx の断りは JSON ではない */ }
			done({ status: answer.statusCode, body: read });
		}).on('error', fail).end(text);
	});
}

const ports = { control: await free_port(), entrance: await free_port(), origin: await free_port() };
const admin = randomBytes(24).toString('hex');
const key = randomBytes(24).toString('hex');
const secret = randomBytes(32).toString('hex');
const control = { port: ports.control };
const as_owner = { 'x-concordia-admin-token': admin };

async function open_control() {
	const child = start('control', resolve(options.concordia), [], {
		CONCORDIA_MODE: 'solo', CONCORDIA_OWNER_CR_USER_ID: 'owner-e2e', CONCORDIA_PORT: String(ports.control), CONCORDIA_DB_PATH: file('cc.db'), CONCORDIA_DB_CREATE: '1',
		CONCORDIA_SECRET_KEY: box, CONCORDIA_ADMIN_TOKEN: admin, CONCORDIA_ADMIN_SETTINGS: '1',
		CONCORDIA_ANA: '1', CONCORDIA_ANA_TENANT: 'e2e', CONCORDIA_ANA_CONFIG: file('ana/ana.json'), CONCORDIA_ANA_DB_PATH: file('ana.db'),
		CONCORDIA_CRON_AGENTS: '1', CONCORDIA_AGENT_ENTRANCE_URL: `https://${kHost}`, CONCORDIA_AGENT_ENTRANCE_PORT: String(ports.entrance),
	});
	await until('Cc が始まる', async () => {
		if (child.exitCode !== null) throw new Error(`Cc が止まった\n${readFileSync(file('control.log'), 'utf8')}`);
		return (await ask(control, 'GET', '/health').catch(() => null))?.status === 200;
	});
	return child;
}
const box = randomBytes(32).toString('base64');

function open_nginx() {
	mkdirSync(file('nginx'));
	execFileSync('openssl', ['req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '2', '-subj', `/CN=${kHost}`, '-addext', `subjectAltName=DNS:${kHost}`, '-keyout', file('entrance.key'), '-out', file('entrance.pem')], { stdio: 'ignore' });
	writeFileSync(file('nginx/secret'), `"${secret}" 1;\n`, { mode: 0o600 });
	const values = { LISTEN: `127.0.0.1:${ports.origin}`, NAME: kHost, ENTRANCE: ports.entrance, CERT: file('entrance.pem'), KEY: file('entrance.key'), SECRET: file('nginx/secret'), LOG: file('nginx/access.log') };
	const template = readFileSync(new URL('../../deploy/agent-entrance.conf.in', import.meta.url), 'utf8');
	writeFileSync(file('nginx/entrance.conf'), template.replace(/^#.*\n/gm, '').replace(/@([A-Z]+)@/g, (_, name) => { assert.ok(values[name], name); return values[name]; }));
	const temp = ['client_body', 'proxy', 'fastcgi', 'uwsgi', 'scgi'].map((name) => `${name}_temp_path ${file(`nginx/${name}`)};`).join(' ');
	writeFileSync(file('nginx/nginx.conf'), `daemon off; master_process off; pid ${file('nginx/pid')}; error_log ${file('nginx/error.log')}; events {} http { ${temp} include ${file('nginx/entrance.conf')}; }\n`);
	return start('nginx', resolve(options.nginx), ['-c', file('nginx/nginx.conf'), '-e', file('nginx/error.log')], {});
}

const sheet = JSON.parse(readFileSync(new URL('../../examples/workflows/officina-article.json', import.meta.url), 'utf8'));
mkdirSync(file('ana'));
writeFileSync(file('ana/ana.json'), JSON.stringify({
	roles: [{ person: 'owner-e2e', roles: ['operator', 'reviewer', 'workflow-editor', 'workflow-publisher'], projects: ['officina'] }],
	workflows: { projects: ['officina'] }, providers: { agentTasks: { projects: ['officina'], agents: ['dots'], maxPerDay: 6, unattended: true } },
}));

let failed = true;
try {
	let cc = await open_control();
	open_nginx();
	const origin = { secure: true, port: ports.origin, ca: readFileSync(file('entrance.pem')) };
	// CloudFront のふり: 公開の名前はそのまま、合言葉を足す (来た物は上書き)
	const front = (method, path, more = {}) => ask(origin, method, path, { ...more, headers: { host: kHost, ...more.headers, 'x-origin-verify': secret } });
	const dots = (method, path, body, headers = {}) => front(method, path, { body, headers: { 'x-excubitor-token': key, ...headers } });
	await until('nginx が始まる', () => ask(origin, 'GET', '/', { headers: { host: kHost } }).catch(() => null));

	// 鍵を置く前は、だれも通さない
	assert.equal((await dots('GET', '/v1/instructions?agent=dots')).status, 401);
	const saved = await ask(control, 'PUT', '/v1/admin/settings', { headers: as_owner, body: { updates: { 'agent_instructions.intake_token': key } } });
	assert.equal(saved.status, 200, JSON.stringify(saved.body));
	assert.deepEqual((await dots('GET', '/v1/instructions?agent=dots')).body, { data: { instructions: [] } });
	console.log('ok 鍵を置くまでは閉じていて、置いた鍵だけが通る');

	// 公開の入り口から届くのは、dots の 3 つの道だけ
	assert.equal((await ask(origin, 'GET', '/v1/instructions?agent=dots', { headers: { host: kHost, 'x-excubitor-token': key } })).status, 403, 'CloudFront を通らない要求');
	assert.equal((await ask(origin, 'GET', '/v1/instructions?agent=dots', { headers: { host: kHost, 'x-excubitor-token': key, 'x-origin-verify': 'wrong' } })).status, 403);
	assert.equal((await front('GET', '/v1/instructions?agent=dots')).status, 401, '鍵の無い要求');
	assert.equal((await dots('GET', '/v1/instructions?agent=dots', undefined, { 'x-excubitor-token': 'wrong' })).status, 401);
	assert.equal((await front('GET', '/v1/instructions?agent=dots', { headers: { authorization: key } })).status, 200, '見出しの名前が選べない相手のための道');
	assert.equal((await dots('GET', '/v1/instructions?agent=muse')).status, 403, '開けていない相手');
	assert.equal((await dots('GET', '/v1/instructions?agent=dots', undefined, { origin: 'https://elsewhere.example' })).status, 403, 'ブラウザの別の場所から');
	const closed = ['/', '/ana', '/ana/workflows', '/health', '/v1/ana/runs', '/v1/ana/workflows', '/v1/ana/decisions', '/v1/admin/settings', '/v1/control/cards', '/v1/sessions', '/v1/instructions/', '/v1/instructions/history',
		'/v1/instructions/history?agent=dots', '/v1/instructions/inst:dots:20270101T000000Z:0a1b2c', '/v1/instructions/../admin/settings', '/v1/instructions/%2e%2e/admin/settings', '/v1/instructions%2f..%2fadmin%2fsettings', '//v1/admin/settings'];
	for (const path of closed) assert.equal((await dots('GET', path, undefined, as_owner)).status, 404, path);
	for (const path of ['/v1/instructions/desk-requests', '/v1/ana/runs', '/v1/ana/workflows', '/v1/admin/settings', '/v1/instructions/history/ack']) assert.equal((await dots('POST', path, {}, as_owner)).status, 404, path);
	assert.equal((await dots('POST', '/v1/instructions', {}, as_owner)).status, 403, '仕事を積む口は外へ開けない');
	for (const method of ['PUT', 'DELETE', 'PATCH']) assert.ok([403, 404].includes((await dots(method, '/v1/instructions?agent=dots')).status), method);
	console.log(`ok 公開の入り口から、ほかの ${closed.length} の道は届かない`);

	// 配る定義を取り込み、人が動かせる版にして、1 件始める
	const made = await ask(control, 'POST', '/v1/ana/workflows', { headers: as_owner, body: { project: 'officina', ...sheet } });
	assert.equal(made.status, 200, JSON.stringify(made.body));
	const uid = made.body.workflow.uid;
	const active = await ask(control, 'POST', `/v1/ana/workflows/${uid}/activate`, { headers: as_owner, body: { rev: made.body.version.rev, digest: made.body.version.digest } });
	assert.equal(active.status, 200, JSON.stringify(active.body));
	assert.equal(active.body.workflow.startable, true, JSON.stringify(active.body.workflow));
	assert.deepEqual(active.body.workflow.notices, []);
	assert.deepEqual(active.body.workflow.steps.map((each) => each.agent ?? each.role), ['dots', 'dots', 'reviewer', 'reviewer', 'reviewer']);
	const begun = await ask(control, 'POST', '/v1/ana/runs', { headers: as_owner, body: { project: 'officina', flow: uid, flowDigest: active.body.workflow.activeDigest, startKey: 'e2e-1', title: 'Officina更新の記事', inputs: { since: 'a'.repeat(40) } } });
	assert.ok([200, 201].includes(begun.status), JSON.stringify(begun.body));
	const run = begun.body.run.id;
	const view = async () => (await ask(control, 'GET', `/v1/ana/runs/${run}`, { headers: as_owner })).body;
	const poll = async () => { await sleep(300); return (await dots('GET', '/v1/instructions?agent=dots&status=pending&limit=10')).body.data.instructions; };

	const [collect] = await until('dots が 1 つ目を受け取る', async () => { const got = await poll(); return got.length && got; });
	assert.equal(collect.title, 'Officina更新の記事の材料を集める');
	const at = (id) => `/v1/instructions/${encodeURIComponent(id)}`; // ID の : を %3A と書く相手でも届く
	assert.equal((await dots('POST', `${at(collect.id)}/ack`, { agent: 'dots' })).status, 202);
	assert.equal((await dots('POST', `/v1/instructions/${collect.id}/ack`, { agent: 'dots' })).status, 200, '同じ受け取りの再送');
	// Cc を落として上げ直しても、頼み直さず、返事はそのまま受かる
	cc.kill('SIGKILL');
	await cc.gone;
	cc = await open_control();
	const found = { from: 'a'.repeat(40), to: 'b'.repeat(40), changes: [{ title: '効果音のスキル', use: '音を式で作れる' }], unmerged: [], unknown: [] };
	const reply = { agent: 'dots', status: 'done', summary: '1 件増えた', detail: found };
	assert.equal((await dots('POST', `${at(collect.id)}/result`, reply)).status, 202);
	assert.equal((await dots('POST', `${at(collect.id)}/result`, reply)).status, 200, '同じ結果の再送');
	assert.equal((await dots('POST', `${at(collect.id)}/result`, { ...reply, summary: '違う結果' })).status, 409);

	const [write] = await until('dots が 2 つ目を受け取る', async () => { const got = await poll(); return got.length && got; });
	assert.equal(write.title, 'Officina更新の記事を書く');
	assert.deepEqual(write.params.previous.detail, found);
	assert.equal((await dots('POST', `/v1/instructions/${write.id}/ack`, { agent: 'dots' })).status, 202);
	const article = { title: '音は式で鳴らす', article: `# 何が増えた？\n${'あ'.repeat(4000)}`, sources: [], check: ['音の数'] };
	assert.equal((await dots('POST', `/v1/instructions/${write.id}/result`, { agent: 'dots', status: 'done', summary: '記事を書いた', detail: article })).status, 202);
	console.log('ok dots が公開の入り口から 2 つの仕事を取り、Cc の上げ直しをまたいで返した');

	const waiting = () => until('人の答えを待つ', async () => (await ask(control, 'GET', '/v1/ana/decisions', { headers: as_owner })).body.decisions[0]);
	const first = await waiting();
	assert.equal(first.canAnswer, true);
	const shown = first.request.find((each) => each.replyOf);
	assert.equal((await ask(control, 'GET', `/v1/ana/runs/${run}/replies/${shown.replyOf}`)).status, 404, '名乗らない人には見せない');
	const read = await ask(control, 'GET', `/v1/ana/runs/${run}/replies/${shown.replyOf}`, { headers: as_owner });
	assert.deepEqual(read.body.detail, article);
	assert.equal((await ask(control, 'POST', `/v1/ana/decisions/${first.id}`, { headers: as_owner, body: { rev: first.rev, choice: 'allow' } })).status, 200);
	const second = await until('公開したかを聞く', async () => { const next = await waiting(); return next.id !== first.id && next; });
	assert.equal(second.command, 'AIノートに置いて公開した');
	assert.equal((await ask(control, 'POST', `/v1/ana/decisions/${second.id}`, { headers: as_owner, body: { rev: second.rev, choice: 'allow' } })).status, 200);
	const ended = await until('終わる', async () => { const now = await view(); return now.run.finishedAt && now; });
	assert.equal(ended.run.status, 'completed', JSON.stringify(ended.run));
	assert.equal((await poll()).length, 0);
	console.log('ok 人が記事を読んで決め、公開したと答えて終わった');

	// 記録に、鍵も合言葉も本文も残らない
	for (const name of ['nginx/access.log', 'nginx/error.log', 'control.log']) {
		const text = readFileSync(file(name), 'utf8');
		for (const word of [key, secret, admin, '音は式で鳴らす', '効果音のスキル']) assert.ok(!text.includes(word), `${name} に、残してはいけない文字がある`);
	}
	assert.ok(!readFileSync(file('nginx/access.log'), 'utf8').includes('agent=dots'));
	console.log('ok 記録に、鍵・合言葉・記事の文は残らない');

	// 続けざまに来ても、Cc まで通す数は限られる
	const flood = await Promise.all(Array.from({ length: 60 }, () => dots('GET', '/v1/instructions?agent=dots')));
	assert.ok(flood.some((each) => each.status === 429) && flood.some((each) => each.status === 200));
	console.log('ok 続けざまの要求は、入り口で断る');
	failed = false;
} finally {
	for (const child of children) child.kill('SIGKILL');
	if (failed) console.error(`記録: ${dir}`);
	else if (!options.keep) rmSync(dir, { recursive: true, force: true });
}
