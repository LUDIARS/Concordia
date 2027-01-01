// Domain: custom-frontend
// 個人の画面の通しの試験 (spec/feature/custom-frontend.md)。手で動かす。CTest には入れていない。
//   node native/tests/e2e/custom_frontend.mjs --concordia <concordia>
// 本物: 管制の Cc (別のプロセス)。画面・登録・許す画面・資格・専用の口・知らせ (WebSocket)・DB を、全部 HTTP の外から使う。
// 偽物: Cernere (この場の小さな物)、TLS の入り口 (省いて 127.0.0.1 に直につなぐ)、個人の画面 (この試験)。claude.ai と Sites は使わない。
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash, randomBytes, randomUUID } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { pathToFileURL } from 'node:url';
import { FakeCernere, free_port, kPublicHost } from './cernere.mjs';

const concordia = resolve(process.argv[process.argv.indexOf('--concordia') + 1]);
const dir = mkdtempSync(join(tmpdir(), 'cc-front-e2e-'));
// 部品は画面の <script> に写して使う物で、export を持たない。写しに export を足して読む
const client = join(dir, 'cc-front.mjs');
writeFileSync(client, `${readFileSync(new URL('../../examples/custom_frontend/cc-front.js', import.meta.url), 'utf8')}\nexport { ccFront, carryByFetch };\n`);
const { ccFront, carryByFetch } = await import(pathToFileURL(client).href);
const kOrigin = 'https://screen.e2e.example';
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const passed = (what) => console.log(`ok - ${what}`);
async function until(what, check, ms = 20_000) {
	for (const end = Date.now() + ms; Date.now() < end; await sleep(50)) {
		const value = await check();
		if (value) return value;
	}
	throw new Error(`時間切れ: ${what}`);
}

const cernere = await new FakeCernere().open();
// 返事をしない Excubitor。Revisor を読む操作は、ここで長く待たされる
const waiting = [];
const slow = http.createServer((request, response) => { if (request.url.endsWith('/services/revisor')) waiting.push(response); else response.writeHead(404).end(); });
await new Promise((done) => slow.listen(0, '127.0.0.1', done));
const [port, front] = [await free_port(), await free_port()];
const kFront = `http://127.0.0.1:${front}`;
const base_env = { PATH: process.env.PATH, CONCORDIA_MODE: 'org', CONCORDIA_PORT: String(port), CONCORDIA_DB_PATH: join(dir, 'cc.db'), CONCORDIA_DB_CREATE: '1', CONCORDIA_SECRET_KEY: randomBytes(32).toString('base64'), CONCORDIA_ADMIN_TOKEN: randomBytes(24).toString('hex'), CONCORDIA_LOOPS: '1', CONCORDIA_EVENT_FEED: '1', CONCORDIA_EXCUBITOR_URL: `http://127.0.0.1:${slow.address().port}`, ...cernere.control_env() };
let said = '';
function start(env) {
	said = '';
	const child = spawn(concordia, [], { cwd: dir, env: { ...base_env, ...env }, stdio: ['ignore', 'ignore', 'pipe'] });
	child.stderr.on('data', (text) => { said += text; });
	child.gone = new Promise((done) => child.once('exit', done));
	return child;
}
const up = (child) => until('起動', async () => { assert.equal(child.exitCode, null, said); return fetch(`http://127.0.0.1:${port}/v1/health`).then((a) => a.ok, () => false); });

// Cc の画面を開いた管理者のブラウザ
let cookie = '';
function browse(method, path, body, more = {}) {
	return new Promise((done, fail) => {
		const own = method === 'GET' ? {} : { origin: `https://${kPublicHost}`, 'sec-fetch-site': 'same-origin', 'content-type': 'application/json' };
		http.request({ host: '127.0.0.1', port, method, path, headers: { host: kPublicHost, cookie, ...own, ...more } }, async (answer) => {
			const text = Buffer.concat(await answer.toArray()).toString();
			let read = text;
			try { read = JSON.parse(text); } catch { /* 画面 */ }
			done({ status: answer.statusCode, body: read, headers: answer.headers });
		}).on('error', fail).end(body === undefined || typeof body === 'string' ? body : JSON.stringify(body));
	});
}
async function ask(path, token, body, origin = kOrigin) {
	const answer = await fetch(kFront + path, { method: 'POST', headers: { 'content-type': 'application/json', authorization: `Bearer ${token}`, ...(origin ? { origin } : {}) }, body: JSON.stringify(body) });
	return { status: answer.status, body: await answer.json().catch(() => null) };
}
// 許す画面を通って、資格を受ける
async function log_in(client, redirect, { key, origin } = {}) {
	const verifier = randomBytes(48).toString('base64url');
	const query = new URLSearchParams({ client_id: client, redirect_uri: redirect, response_type: 'code', code_challenge_method: 'S256', code_challenge: createHash('sha256').update(verifier).digest('base64url'), state: randomUUID() });
	const page = await browse('GET', `/fronts/authorize?${query}`);
	assert.equal(page.status, 200, String(page.body));
	query.set('answer', 'allow');
	// ブラウザは、referrer を出さない画面からの form の送信に、発信元を付けない
	const from = page.headers['referrer-policy'] === 'no-referrer' ? { origin: 'null' } : {};
	const back = await browse('POST', '/fronts/authorize', query.toString(), { 'content-type': 'application/x-www-form-urlencoded', ...from });
	assert.equal(back.status, 303);
	const where = new URL(back.headers.location);
	assert.equal(where.origin + where.pathname, redirect);
	assert.equal(where.searchParams.get('state'), query.get('state'));
	const told = await fetch(`${kFront}/oauth/token`, { method: 'POST', headers: origin ? { origin } : {}, body: new URLSearchParams({ grant_type: 'authorization_code', client_id: client, redirect_uri: redirect, code_verifier: verifier, code: where.searchParams.get('code'), ...(key ? { client_secret: key } : {}) }) });
	assert.equal(told.status, 200);
	return (await told.json()).access_token;
}
async function front_app(body) {
	const made = await browse('POST', '/v1/admin/fronts', body);
	assert.equal(made.status, 200, JSON.stringify(made.body));
	assert.equal((await browse('POST', `/v1/admin/fronts/${made.body.front.id}/approve`, {})).status, 200);
	return made.body.front.id;
}
const view = async () => (await browse('GET', '/v1/admin/fronts')).body;
function listen(token, session, origin = kOrigin, op = 'cards.list') {
	const socket = new WebSocket(`ws://127.0.0.1:${front}/front/v1/live`, origin ? { headers: { origin } } : undefined);
	const line = { socket, got: [], closed: null };
	socket.addEventListener('open', () => socket.send(JSON.stringify({ type: 'start', token, session, reads: [{ key: 'cards', op }], known: {} })));
	socket.addEventListener('message', (event) => line.got.push(JSON.parse(event.data)));
	socket.addEventListener('close', (event) => { line.closed = event.code; });
	socket.addEventListener('error', () => { line.failed = true; });
	return line;
}

let cc;
try {
	// 設定が片方だけ・SSO の名前と同じなら、起動しない
	for (const env of [{ CONCORDIA_FRONT_PORT: String(front) }, { CONCORDIA_FRONT_URL: kFront }, { CONCORDIA_FRONT_URL: `https://${kPublicHost}`, CONCORDIA_FRONT_PORT: String(front) }]) assert.equal(await start(env).gone, 2);
	// 設定が無ければ、口も画面も無い
	cc = start({});
	await up(cc);
	assert.equal(await fetch(kFront).then(() => true, () => false), false);
	const login = await browse('GET', '/', undefined, { 'cf-access-jwt-assertion': 'alice' });
	cookie = login.headers['set-cookie'][0].split(';')[0];
	assert.equal((await browse('GET', '/v1/admin/fronts')).status, 404);
	cc.kill('SIGTERM');
	await cc.gone;
	passed('設定がそろわなければ開かず、片方だけなら起動しない');

	cc = start({ CONCORDIA_FRONT_URL: kFront, CONCORDIA_FRONT_PORT: String(front) });
	await up(cc);
	cookie = '';
	assert.notEqual((await browse('GET', '/fronts')).status, 200);
	assert.notEqual((await browse('GET', '/v1/admin/fronts')).status, 200);
	cookie = (await browse('GET', '/', undefined, { 'cf-access-jwt-assertion': 'alice' })).headers['set-cookie'][0].split(';')[0];
	const page = await browse('GET', '/fronts');
	assert.equal(page.status, 200);
	assert.match(page.headers['content-security-policy'], /script-src 'sha256-/);
	passed('画面は、Cernere でログインした人にだけ出る');

	const site = await front_app({ name: '静的な画面', kind: 'site', origin: kOrigin, redirect: `${kOrigin}/back`, grants: ['cards:read', 'loops:read'] });
	const token = await log_in(site, `${kOrigin}/back`, { origin: kOrigin });
	const hello = await ask('/front/v1/connect', token, { contract: 'cc-front/1', app: site, page: 'v1' });
	assert.equal(hello.status, 200, JSON.stringify(hello.body));
	assert.equal(hello.body.user, cernere.user_id());
	const { session } = hello.body;
	const reads = [{ key: 'cards', op: 'cards.list' }, { key: 'loops', op: 'loops.list' }];
	const first = await ask('/front/v1/sync', token, { session, reads });
	assert.deepEqual(first.body.results.map((one) => one.state), ['changed', 'changed'], JSON.stringify(first.body));
	const known = Object.fromEntries(first.body.results.map((one) => [one.key, one.mark]));
	assert.equal((await ask('/front/v1/sync', token, { session, reads, known })).body.results[0].state, 'same');
	assert.equal((await ask('/front/v1/sync', token, { session, reads }, 'https://evil.example')).status, 403);
	passed('静的な画面: 許す画面・資格・まとめ読みが、本物の口でつながる');

	const line = listen(token, session);
	await until('最初の知らせ', () => line.got.find((each) => each.type === 'changes'));
	assert.equal((await view()).connections[0].state, 'live');
	assert.equal((await view()).connections[0].user, cernere.user_id());
	line.socket.send('{"type":"ping"}');
	await until('pong', () => line.got.find((each) => each.type === 'pong'));
	// カードを 1 枚足すと、頼まなくても届く
	const db = new DatabaseSync(join(dir, 'cc.db'));
	db.prepare("INSERT INTO control_cards (id,source_kind,source_key,card_kind,summary,state,raised_at,created_at,updated_at) VALUES ('e2e-card','e2e','one','human_judgment','知らせの試験','open',?1,?1,?1)").run(Date.now());
	db.close();
	const change = await until('カードの知らせ', () => line.got.filter((each) => each.type === 'changes')[1]);
	assert.match(JSON.stringify(change.results[0]), /知らせの試験/);
	passed('変わった物は、WebSocket で Cc から届く');

	// 起きた事の一覧。前に読んだ印の後だけが返り、許可の無い出どころは名前で分かる
	const log_grants = { name: '出来事の画面', kind: 'site', origin: kOrigin, redirect: `${kOrigin}/back` };
	const log = await front_app({ ...log_grants, grants: ['events:read', 'cards:read'] });
	const log_token = await log_in(log, `${kOrigin}/back`, { origin: kOrigin });
	const log_session = (await ask('/front/v1/connect', log_token, { contract: 'cc-front/1', app: log })).body.session;
	const feed = async (input = {}, who = [log_token, log_session]) => (await ask('/front/v1/sync', who[0], { session: who[1], reads: [{ key: 'log', op: 'events.list', input }] })).body.results[0].data;
	const logged = await until('出来事', async () => { await sleep(1500); const data = await feed(); return data.events.length > 0 && data; });
	assert.deepEqual([logged.events[0].kind, logged.events[0].title, logged.events[0].subject], ['card.raised', '知らせの試験', 'e2e-card']);
	assert.deepEqual(Object.fromEntries(logged.sources.map((each) => [each.origin, each.state])), { nexus: 'off', cloud: 'off', github: 'off', revisor: 'not_granted', excubitor: 'not_granted', hub: 'off', cards: 'on', loops: 'not_granted', hooks: 'off' });
	const after = await feed({ after: logged.cursor });
	assert.deepEqual([after.events, after.continued, after.cursor], [[], true, logged.cursor]);
	// 許可の少ない画面には、同じ人の同じ読み方でも、写しからカードが漏れない
	const less = await front_app({ ...log_grants, grants: ['events:read'] });
	const less_token = await log_in(less, `${kOrigin}/back`, { origin: kOrigin });
	const less_session = (await ask('/front/v1/connect', less_token, { contract: 'cc-front/1', app: less })).body.session;
	assert.deepEqual((await feed({}, [less_token, less_session])).events, []);
	assert.equal((await browse('GET', '/v1/event-feed')).body.events[0].subject, 'e2e-card');
	for (const id of [log, less]) assert.equal((await browse('POST', `/v1/admin/fronts/${id}/stop`, {})).status, 200);
	passed('起きた事の一覧: 続きだけを読め、許可の無い物は出ない');

	const stranger = listen(token, session, 'https://evil.example');
	await until('断り', () => stranger.failed || stranger.closed !== null);
	assert.equal(stranger.got.length, 0);
	const forged = listen('ccf_wrong', session);
	await until('断り', () => forged.closed === 4003);
	passed('知らない発信元と、偽の資格の WebSocket は断る');

	const connection = (await view()).connections[0].id;
	assert.equal((await browse('POST', `/v1/admin/fronts/connections/${connection}/disconnect`, {})).status, 200);
	await until('切断', () => line.closed === 4003);
	assert.equal((await ask('/front/v1/sync', token, { session, reads })).status, 409);
	assert.equal((await view()).connections.length, 0);
	passed('管理者が切ると、知らせも読み取りもすぐ止まる');

	// 1 つの画面が遅い物を読んでいる間も、管理者の画面と切断は待たない
	const heavy = await front_app({ name: '遅い画面', kind: 'site', origin: kOrigin, redirect: `${kOrigin}/back`, grants: ['prs:read'] });
	const heavy_token = await log_in(heavy, `${kOrigin}/back`, { origin: kOrigin });
	const heavy_session = (await ask('/front/v1/connect', heavy_token, { contract: 'cc-front/1', app: heavy })).body.session;
	const stuck = listen(heavy_token, heavy_session, kOrigin, 'prs.local');
	await until('遅い読み取り', () => stuck.got.length > 0 && waiting.length > 0);
	const asked = Date.now();
	assert.equal((await view()).connections[0].state, 'live');
	assert.equal((await browse('POST', `/v1/admin/fronts/${heavy}/stop`, {})).status, 200);
	await until('切断', () => stuck.closed === 4003);
	assert.ok(Date.now() - asked < 3000, `${Date.now() - asked} ms`);
	for (const response of waiting) response.writeHead(404).end();
	await sleep(300);
	assert.deepEqual(stuck.got.map((each) => each.type), ['started']);
	passed('遅い物を読んでいる画面も、止めればすぐ切れ、読み終えた中身は届かない');

	// Artifact の代わり (claude.ai のコネクタと同じ要求の形)
	const art = await front_app({ name: 'Artifact の画面', kind: 'artifact', grants: ['cards:read', 'workflows:write'] });
	const claude = await log_in('cc-claude', 'https://claude.ai/api/mcp/auth_callback');
	const tool = async (name, input) => JSON.parse((await ask('/mcp', claude, { jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name, arguments: input } }, '')).body.result.content[0].text);
	const opened = await tool('front_connect', { contract: 'cc-front/1', app: art });
	assert.equal((await tool('front_sync', { session: opened.session, reads: [{ key: 'cards', op: 'cards.list' }] })).results[0].state, 'changed');
	assert.equal((await tool('front_act', { session: opened.session, requestId: 'd', op: 'workflows.draft', input: { draft: {} } })).error, 'workflows_not_open');
	assert.equal((await tool('front_act', { session: opened.session, requestId: 'e', op: 'cards.answer', input: {} })).error, 'operation_not_listed');
	assert.equal((await view()).connections[0].selfDeclared, true);
	passed('コネクタの道: 道具 4 つで読め、人の操作は無い');

	// サーバ側のある画面 (Sites のサーバ側の代わり)
	const relay = await front_app({ name: 'サーバ側のある画面', kind: 'relay', origin: 'https://relay.e2e.example', redirect: 'https://relay.e2e.example/back', grants: ['cards:read'] });
	const { key } = (await browse('POST', `/v1/admin/fronts/${relay}/key`, {})).body;
	const through = await log_in(relay, 'https://relay.e2e.example/back', { key });
	const joined = (await ask('/front/v1/connect', through, { contract: 'cc-front/1', app: relay }, '')).body;
	assert.equal((await ask('/front/v1/sync', through, { session: joined.session, reads: [{ key: 'cards', op: 'cards.list' }] }, '')).body.results[0].state, 'changed');
	const far = listen(through, joined.session, '');
	await until('サーバ側の知らせ', () => far.got.find((each) => each.type === 'changes'));
	passed('サーバ側のある画面: 鍵と本人の資格でつながり、知らせも届く');

	// 各自が写して使う部品 (examples/custom_frontend/cc-front.js) も、本物の口でつながる
	const got = {};
	const states = [];
	const screen = ccFront({ app: relay, reads: [{ key: 'cards', op: 'cards.list' }], carry: carryByFetch(kFront, () => through), onData: (name, data) => { got[name] = data; }, onState: (each) => states.push(each.state) });
	await screen.start();
	assert.ok(got.cards.cards.length >= 1);
	await screen.sync();
	assert.deepEqual([states.at(-1), screen.count.changed, screen.count.same], ['live', 1, 1]);
	assert.equal((await screen.act('cards.answer')).error, 'operation_not_listed');
	screen.stop();
	passed('各自が写して使う部品が、本物の口でつながる');

	assert.equal((await browse('POST', '/v1/admin/fronts/people/revoke', { user: cernere.user_id() })).status, 200);
	await until('取り消し', () => far.closed === 4003);
	assert.equal((await ask('/front/v1/sync', through, { session: joined.session, reads }, '')).status, 401);
	assert.equal((await view()).connections.length, 0);
	passed('人の資格を取り消すと、その人の画面が全部切れる');

	cc.kill('SIGTERM');
	assert.equal(await cc.gone, 0);
	cc = start({ CONCORDIA_FRONT_URL: kFront, CONCORDIA_FRONT_PORT: String(front) });
	await up(cc);
	assert.equal((await view()).fronts.length, 6);
	for (const secret of [token, claude, through, key, session]) assert.ok(!said.includes(secret));
	passed('起動し直しても登録は残り、記録に資格は出ない');
} catch (error) {
	console.error(said);
	throw error;
} finally {
	cc?.kill('SIGKILL');
	await cernere.close();
	slow.closeAllConnections();
	slow.close();
	rmSync(dir, { recursive: true, force: true });
}
