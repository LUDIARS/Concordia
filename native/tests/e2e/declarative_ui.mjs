// Domain: declarative-ui
// Cc 自身の画面 (/ui) の通しの試験 (spec/feature/declarative-ui.md)。手で動かす。CTest には入れていない。
//   node native/tests/e2e/declarative_ui.mjs --concordia <concordia> [--keep]
// 本物: 管制の Cc (別のプロセス)。画面の配り方・接続・まとめ読み・答え・個人の画面の登録と承認・DB を、全部 HTTP の外から使う。
// 偽物: Cernere (この場の小さな物)、TLS の入り口 (省いて 127.0.0.1 に直につなぐ)。画面の描き方は、ここでは見ない。
// --keep は、試験の後も動かしたままにして、ブラウザで開くための物 (住所と cookie) を 1 行の JSON で出す。
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdtempSync, rmSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { FakeCernere, free_port, kPublicHost } from './cernere.mjs';

const concordia = resolve(process.argv[process.argv.indexOf('--concordia') + 1]);
const dir = mkdtempSync(join(tmpdir(), 'cc-ui-e2e-'));
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const passed = (what) => console.log(`ok - ${what}`);
const cernere = await new FakeCernere().open();
const [port, front] = [await free_port(), await free_port()];
const env = { PATH: process.env.PATH, CONCORDIA_MODE: 'org', CONCORDIA_PORT: String(port), CONCORDIA_DB_PATH: join(dir, 'cc.db'), CONCORDIA_DB_CREATE: '1', CONCORDIA_SECRET_KEY: randomBytes(32).toString('base64'), CONCORDIA_ADMIN_TOKEN: randomBytes(24).toString('hex'), CONCORDIA_LOOPS: '1', CONCORDIA_EVENT_FEED: '1', CONCORDIA_FRONT_URL: `http://127.0.0.1:${front}`, CONCORDIA_FRONT_PORT: String(front), ...cernere.control_env() };
let said = '';
function start(more) {
	said = '';
	const child = spawn(concordia, [], { cwd: dir, env: { ...env, ...more }, stdio: ['ignore', 'ignore', 'pipe'] });
	child.stderr.on('data', (text) => { said += text; });
	child.gone = new Promise((done) => child.once('exit', done));
	return child;
}
async function up(child) {
	for (const end = Date.now() + 20_000; Date.now() < end; await sleep(50)) {
		assert.equal(child.exitCode, null, said);
		if (await fetch(`http://127.0.0.1:${port}/v1/health`).then((a) => a.ok, () => false)) return;
	}
	throw new Error(`起動しない: ${said}`);
}

let cookie = '';
function browse(method, path, body, more = {}) {
	return new Promise((done, fail) => {
		const own = method === 'GET' ? {} : { origin: `https://${kPublicHost}`, 'sec-fetch-site': 'same-origin', 'content-type': 'application/json' };
		http.request({ host: '127.0.0.1', port, method, path, headers: { host: kPublicHost, cookie, ...own, ...more } }, async (answer) => {
			const text = Buffer.concat(await answer.toArray()).toString();
			let read = text;
			try { read = JSON.parse(text); } catch { /* 画面 */ }
			done({ status: answer.statusCode, body: read, headers: answer.headers });
		}).on('error', fail).end(body === undefined ? undefined : JSON.stringify(body));
	});
}
const log_in = async () => { cookie = (await browse('GET', '/', undefined, { 'cf-access-jwt-assertion': 'alice' })).headers['set-cookie'][0].split(';')[0]; };
const ui = (verb, body, more) => browse('POST', `/ui/v1/${verb}`, body, more);

let cc;
try {
	assert.equal(await start({ CONCORDIA_DECLARATIVE_UI: 'yes' }).gone, 2);
	cc = start({});
	await up(cc);
	await log_in();
	assert.equal((await browse('GET', '/ui')).status, 404);
	assert.equal((await ui('connect', { contract: 'cc-front/1' })).status, 404);
	cc.kill('SIGTERM');
	await cc.gone;
	passed('設定が無ければ画面も口も無く、分からない値なら起動しない');

	cc = start({ CONCORDIA_DECLARATIVE_UI: '1' });
	await up(cc);
	cookie = '';
	assert.notEqual((await browse('GET', '/ui')).status, 200);
	assert.notEqual((await ui('connect', { contract: 'cc-front/1' })).status, 200);
	await log_in();
	const page = await browse('GET', '/ui');
	assert.equal(page.status, 200);
	assert.match(page.headers['content-security-policy'], /script-src 'self'/);
	for (const name of ['page.js', 'declaration.js', 'screen.js', 'screen.css', 'cc-front.js']) assert.equal((await browse('GET', `/ui/${name}`)).status, 200, name);
	const declarations = (await browse('GET', '/ui/declarations.json')).body;
	const { operations } = (await browse('GET', '/ui/operations.json')).body;
	assert.equal(declarations.filter((one) => one.kind === 'app').length, 1);
	passed('画面と宣言は、Cernere でログインした人にだけ出る');

	const hello = await ui('connect', { contract: 'cc-front/1', page: 'e2e' });
	assert.equal(hello.status, 200, JSON.stringify(hello.body));
	const { session } = hello.body;
	assert.ok(hello.body.humans.includes('cards.answer') && hello.body.humans.includes('fronts.approve'));
	// 標準の画面が読む物の全部が、本物の口で読める
	const reads = [...new Set(declarations.flatMap((one) => Object.values(one.reads ?? {}).map((each) => each.op)))];
	for (const op of reads) {
		assert.equal(operations[op].level, 'read', op);
		const need = Object.keys(operations[op].input.properties).filter((name) => operations[op].input.required?.includes(name));
		if (need.length) continue;
		const { body } = await ui('sync', { session, reads: [{ key: 'one', op }] });
		assert.equal(body.results[0].state, 'changed', `${op}: ${JSON.stringify(body).slice(0, 300)}`);
	}
	passed(`標準の画面が読む ${reads.length} 個の操作が、本物の口で読める`);

	const db = new DatabaseSync(join(dir, 'cc.db'));
	const put = db.prepare("INSERT INTO control_cards (id,source_kind,source_key,card_kind,summary,state,raised_at,created_at,updated_at,owner_user_id) VALUES (?1,?2,?1,'human_judgment',?3,'open',?4,?4,?4,?5)");
	put.run('mine', 'nexus-judgment:site-1', '自分が答えるカード', Date.now(), cernere.user_id());
	put.run('other', 'nexus-judgment:site-2', 'ほかの人のカード', Date.now(), 'someone-else');
	put.run('elsewhere', 'e2e', '元の所で片づくカード', Date.now(), null);
	db.close();
	const cards = async () => Object.fromEntries((await ui('sync', { session, reads: [{ key: 'cards', op: 'cards.list', input: { state: 'open' } }] })).body.results[0].data.cards.map((card) => [card.id, card.answer.kind]));
	assert.deepEqual(await cards(), { mine: 'text', other: 'none', elsewhere: 'none' });
	const answer = { session, requestId: 'answer-1', op: 'cards.answer', input: { id: 'mine', answer: 'よい' } };
	const first = await ui('act', answer);
	assert.ok(first.status >= 200 && first.status < 300, JSON.stringify(first.body));
	assert.equal((await ui('act', answer)).body.repeated, true);
	const refused = await ui('act', { ...answer, requestId: 'answer-2', input: { id: 'other', answer: 'よい' } });
	assert.deepEqual([refused.status, refused.body.error], [403, 'owner_only']);
	passed('カード: 答えられるかが分かり、本人だけが、1 回だけ答えられる');

	const made = await ui('act', { session, requestId: 'front-1', op: 'fronts.register', input: { name: '朝の画面', kind: 'artifact', grants: ['cards:read'] } });
	assert.ok(made.status >= 200 && made.status < 300, JSON.stringify(made.body));
	const approved = await ui('act', { session, requestId: 'front-2', op: 'fronts.approve', input: { id: made.body.front.id } });
	assert.ok(approved.status >= 200 && approved.status < 300, JSON.stringify(approved.body));
	assert.equal((await browse('GET', '/v1/admin/fronts')).body.fronts[0].state, 'approved');
	passed('個人の画面を、宣言から描いた画面で登録して承認できる');

	// 別の画面・道具の鍵・別のログインからは使えない
	for (const more of [{ origin: 'https://evil.example', 'sec-fetch-site': 'cross-site' }, { 'sec-fetch-site': 'same-site' }]) assert.equal((await ui('act', { ...answer, requestId: 'x' }, more)).status, 403);
	assert.equal((await ui('act', { ...answer, requestId: 'x' }, { 'x-concordia-client-token': 'cct_x' })).status, 403);
	const before = cookie;
	cookie = '';
	assert.notEqual((await ui('sync', { session, reads: [{ key: 'one', op: 'cards.list' }] })).status, 200);
	cookie = before;
	passed('別の発信元、道具の鍵、ログインの無い人からは使えない');
	assert.ok(!said.includes(session));

	if (process.argv.includes('--keep')) {
		console.log(JSON.stringify({ port, host: kPublicHost, cookie, admin: env.CONCORDIA_ADMIN_TOKEN, db: join(dir, 'cc.db'), user: cernere.user_id() }));
		await new Promise((done) => process.once('SIGTERM', done).once('SIGINT', done));
	}
	cc.kill('SIGTERM');
	assert.equal(await cc.gone, 0);
	passed('止めると、きれいに終わる');
} catch (error) {
	console.error(said);
	throw error;
} finally {
	cc?.kill('SIGKILL');
	await cernere.close();
	rmSync(dir, { recursive: true, force: true });
}
