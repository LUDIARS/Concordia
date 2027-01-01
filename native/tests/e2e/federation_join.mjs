// Domain: federation-join
// 接続の申請の通しの試験 (spec/feature/federation-join.md)。手で動かす。CTest には入れていない。
//   node native/tests/e2e/federation_join.mjs --concordia <concordia> --runner <nexus-runner>
// 本物: 管制の Cc と、Nexus の nexus-runner (どちらも別のプロセス)。申請・認める画面・受け取り・TLS の WebSocket・DB を、外から使う。
// 偽物: Cernere (cernere.mjs)、Cloudflare とトンネル (この場の TLS の入り口。相手の番地を書き直して 127.0.0.1 へ渡す。道は絞らない)。
// AI は動かさない (受け入れは持ち主の許可待ちのまま)。
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import net from 'node:net';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { FakeCernere, free_port, kPublicHost } from './cernere.mjs';

const given = (name) => resolve(process.argv[process.argv.indexOf(name) + 1]);
const [concordia, runner] = [given('--concordia'), given('--runner')];
const dir = mkdtempSync(join(tmpdir(), 'cc-join-e2e-'));
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const passed = (what) => console.log(`ok - ${what}`);
async function until(what, check, ms = 30_000) {
	for (const end = Date.now() + ms; Date.now() < end; await sleep(50)) {
		const value = await check();
		if (value) return value;
	}
	throw new Error(`時間切れ: ${what}`);
}

const cernere = await new FakeCernere().open();
const [port, federation, ask_port, ws_port, edge_port] = await Promise.all([1, 2, 3, 4, 5].map(free_port));

// 入り口。TLS を終わらせ、相手の番地を書き直して渡す
execFileSync('openssl', ['req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '2', '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost', '-keyout', join(dir, 'edge.key'), '-out', join(dir, 'edge.pem')], { stdio: 'ignore' });
const kEdge = `https://localhost:${edge_port}`;
const edge = { caller: '203.0.113.9', seen: [], secrets: new Set(), fault: null, lose: null, links: new Set() };
const forwarded = (headers) => ({ ...headers, 'cf-connecting-ip': edge.caller, 'cf-ray': 'e2e' });
const edge_server = https.createServer({ key: readFileSync(join(dir, 'edge.key')), cert: readFileSync(join(dir, 'edge.pem')) }, async (ask, answer) => {
	const body = Buffer.concat(await ask.toArray());
	edge.seen.push(`${ask.method} ${ask.url}`);
	for (const [name, value] of Object.entries(JSON.parse(body.toString() || '{}'))) if (/Key$|^claimId$/.test(name)) edge.secrets.add(value);
	const fault = edge.fault?.(ask.url);
	if (fault) return answer.writeHead(fault, fault === 302 ? { location: 'https://login.example/' } : {}).end('<html>login</html>');
	http.request({ host: '127.0.0.1', port: ask_port, method: ask.method, path: ask.url, headers: forwarded(ask.headers) }, async (from) => {
		const text = Buffer.concat(await from.toArray());
		try { const { token } = JSON.parse(text); if (token) edge.secrets.add(token); } catch { /* JSON でない */ }
		if (edge.lose?.(ask.url)) return ask.socket.destroy(); // Cc は渡したのに、答えが届かない
		answer.writeHead(from.statusCode, from.headers).end(text);
	}).on('error', () => answer.writeHead(502).end()).end(body);
}).on('upgrade', (ask, socket) => {
	edge.seen.push(`WS ${ask.url}`);
	const fault = edge.fault?.(ask.url);
	if (fault) return socket.end(`HTTP/1.1 ${fault} x\r\nlocation: https://login.example/\r\ncontent-length: 0\r\nconnection: close\r\n\r\n`);
	const inside = net.connect(ws_port, '127.0.0.1', () => {
		inside.write(`GET ${ask.url} HTTP/1.1\r\n${Object.entries(forwarded(ask.headers)).map(([name, value]) => `${name}: ${value}\r\n`).join('')}\r\n`);
		inside.pipe(socket).pipe(inside);
	});
	const both = { cut() { inside.destroy(); socket.destroy(); } };
	edge.links.add(both);
	for (const one of [inside, socket]) one.on('error', () => both.cut()).on('close', () => { both.cut(); edge.links.delete(both); });
}).listen(edge_port, '127.0.0.1');
const count = (what) => edge.seen.filter((line) => line === what).length;

const env = { PATH: process.env.PATH, CONCORDIA_MODE: 'org', CONCORDIA_PORT: String(port), CONCORDIA_DB_PATH: join(dir, 'cc.db'), CONCORDIA_DB_CREATE: '1', CONCORDIA_SECRET_KEY: randomBytes(32).toString('base64'), CONCORDIA_ADMIN_TOKEN: randomBytes(24).toString('hex'),
	CONCORDIA_FEDERATION_LISTEN: '1', CONCORDIA_FEDERATION_LISTEN_HOST: '127.0.0.1', CONCORDIA_FEDERATION_LISTEN_PORT: String(federation), CONCORDIA_FEDERATION_ENTRANCE_URL: kEdge, CONCORDIA_FEDERATION_ENTRANCE_PORT: String(ask_port), CONCORDIA_FEDERATION_ENTRANCE_WS_PORT: String(ws_port), ...cernere.control_env() };
const logs = { cc: '', nexus: '' };
function run(name, command, args, options) {
	const child = spawn(command, args, { stdio: ['ignore', 'pipe', 'pipe'], ...options });
	child.said = '';
	for (const from of [child.stdout, child.stderr]) from.on('data', (text) => { child.said += text; logs[name] += text; });
	child.gone = new Promise((done) => child.once('exit', done));
	return child;
}
let control;
async function start_control() {
	control = run('cc', concordia, [], { cwd: dir, env });
	await until('Cc の起動', async () => { assert.equal(control.exitCode, null, control.said); return fetch(`http://127.0.0.1:${port}/v1/health`).then((a) => a.ok, () => false); });
}
// クラウドの Nexus。秘密は設定にも環境にも無い
const home = join(dir, 'nexus');
mkdirSync(join(home, 'demo'), { recursive: true });
writeFileSync(join(home, 'runner.json'), JSON.stringify({ contract: 'subscription', accept_from_control: 'approval', projects: { demo: join(home, 'demo') }, controls: [{ name: 'aws', url: `wss://localhost:${edge_port}/federation/ws`, site_id: 'dots-cloud', join: { name: 'dots のクラウド' } }] }));
const start_runner = () => run('nexus', runner, ['--config', join(home, 'runner.json')], { cwd: home, env: { PATH: process.env.PATH, HOME: home, SSL_CERT_FILE: join(dir, 'edge.pem') } });

let cookie = '';
function browse(method, path, body, more = {}) {
	return new Promise((done, fail) => {
		const own = method === 'GET' ? {} : { origin: `https://${kPublicHost}`, 'sec-fetch-site': 'same-origin', 'content-type': 'application/json' };
		http.request({ host: '127.0.0.1', port, method, path, headers: { host: kPublicHost, cookie, ...own, ...more } }, async (answer) => {
			const text = Buffer.concat(await answer.toArray()).toString();
			let read = text;
			try { read = JSON.parse(text); } catch { /* 画面 */ }
			done({ status: answer.statusCode, body: read, headers: answer.headers });
		}).on('error', fail).end(body === undefined ? body : JSON.stringify(body));
	});
}
const kJoins = '/v1/admin/federation-joins';
const joins = async () => (await browse('GET', kJoins)).body.joins;
const decide = (id, verb, body = {}) => browse('POST', `${kJoins}/${id}/${verb}`, body);
const code_of = (child) => until('番号', () => { assert.equal(child.exitCode, null, child.said); return child.said.match(/with this code: (\S+)/)?.[1]; });
const waiting = async () => until('申請', async () => (await joins()).find((one) => one.state === 'pending'));
async function allow(child) {
	const code = await code_of(child);
	const { id } = await waiting();
	assert.equal((await decide(id, 'approve', { code })).status, 200);
	return until('接続', async () => (await joins()).find((one) => one.id === id && one.connected && one.capacity !== null));
}

try {
	await start_control();
	const login = await browse('GET', '/joins', undefined, { 'cf-access-jwt-assertion': await cernere.assertion() });
	assert.equal(login.status, 200, String(login.body));
	cookie = String(login.headers['set-cookie']).split(';')[0];

	// 申請 → 人の許可 → 受け取り → 新しい WSS → 空き 0
	let nexus = start_runner();
	const code = await code_of(nexus);
	const asked = await waiting();
	assert.ok(!JSON.stringify(asked).includes(code));
	assert.equal(count('WS /federation/ws'), 0);
	assert.equal((await decide(asked.id, 'approve', { code: 'AAAA-AAAA' })).body.error, 'wrong_code');
	await sleep(6000); // 待っている間は、自分の申請の様子だけを聞く
	assert.deepEqual([...new Set(edge.seen)], ['POST /federation/join', 'POST /federation/join/status']);
	const live = await allow(nexus);
	assert.deepEqual([live.siteId, live.scope, live.capacity, live.state], ['dots-cloud', 'connect', 0, 'claimed']);
	assert.deepEqual([...new Set(edge.seen)], ['POST /federation/join', 'POST /federation/join/status', 'POST /federation/join/claim', 'WS /federation/ws']);
	passed('未登録から、申請・許可・受け取り・TLS の新しい WebSocket・接続と空き 0 の表示まで');

	// 秘密が残る場所
	const secrets = [...edge.secrets];
	assert.equal(secrets.length, 4); // 問い合わせの鍵・受け取りの鍵・受け取りの番号・資格
	const token = secrets.at(-1);
	const exposed = (where, text) => { for (const secret of secrets) assert.ok(!text.includes(secret), `秘密が ${where} に出ている`); };
	exposed('Nexus のコマンドライン', readFileSync(`/proc/${nexus.pid}/cmdline`, 'latin1'));
	exposed('Nexus の環境', readFileSync(`/proc/${nexus.pid}/environ`, 'latin1'));
	passed('鍵と資格は、コマンドラインにも環境にも出ない');

	// 渡した資格は、つなぐ事のほかに使えない
	const nexus_api = await fetch(`http://127.0.0.1:${port}/v1/nexus/usage`, { method: 'POST', headers: { authorization: `Bearer ${token}`, 'x-concordia-site-id': 'dots-cloud', 'content-type': 'application/json' }, body: '{}' });
	assert.equal(nexus_api.status, 403);
	for (const path of ['/v1/federation/sites', '/v1/settings', kJoins]) {
		const answer = await fetch(`http://127.0.0.1:${port}${path}`, { headers: { authorization: `Bearer ${token}`, 'x-concordia-site-id': 'dots-cloud', 'cf-connecting-ip': '203.0.113.9' } });
		assert.ok([401, 403].includes(answer.status), `${path}: ${answer.status}`);
	}
	// 入り口から届く道
	const through = (path, options = {}) => new Promise((done, fail) => https.request(`${kEdge}${path}`, { ca: readFileSync(join(dir, 'edge.pem')), servername: 'localhost', ...options }, (answer) => { answer.resume(); done(answer.statusCode); }).on('error', fail).end(options.body));
	for (const path of ['/', '/health', '/joins', '/v1/health', '/v1/federation/sites', '/v1/nexus/usage', '/federation/join/cancel']) assert.equal(await through(path, { method: 'POST' }), 404, path);
	assert.equal(await through('/federation/join', { method: 'POST', headers: { origin: 'https://evil.example' } }), 403);
	assert.equal(await through('/federation/join', { method: 'POST', headers: { host: 'evil.example' } }), 403);
	const straight = await fetch(`http://127.0.0.1:${ask_port}/federation/join`, { method: 'POST', body: '{}' });
	assert.equal(straight.status, 403);
	passed('資格は接続だけに使え、入り口からは申請と WebSocket のほかに届かない');

	// Cloudflare の都合で切れる・Cc が再起動する
	const before = edge.seen.filter((line) => line.startsWith('POST')).length;
	for (let i = 1; i <= 2; ++i) {
		const had = count('WS /federation/ws');
		for (const link of edge.links) link.cut();
		await until('つなぎ直し', async () => count('WS /federation/ws') > had && (await joins())[0].connected && (await joins())[0].capacity === 0);
	}
	control.kill('SIGTERM');
	await control.gone;
	await start_control();
	await until('Cc の再起動の後のつなぎ直し', async () => (await joins())[0].connected, 90_000);
	assert.equal(edge.seen.filter((line) => line.startsWith('POST')).length, before);
	assert.equal((await joins()).length, 1);
	passed('切れても、Cc が再起動しても、同じ資格で自動でつなぎ直し、申請はやり直さない');

	// 取り消し
	assert.equal((await decide(live.id, 'revoke')).status, 200);
	assert.equal(await nexus.gone, 3);
	assert.match(nexus.said, /refused this runner's connection token/);
	const after = edge.seen.length;
	await sleep(3000);
	assert.equal(edge.seen.length, after);
	passed('取り消すとその場で切れ、Nexus は古い資格を使わずに止まる');

	// つなぎ直しの申請。受け取りの答えが 1 度届かない
	edge.lose = (path) => path.endsWith('/claim') && count('POST /federation/join/claim') === 2;
	nexus = start_runner();
	const again = await allow(nexus);
	edge.lose = null;
	assert.notEqual(again.id, live.id);
	assert.equal(count('POST /federation/join/claim'), 3);
	assert.ok(![...edge.secrets].slice(4).includes(token));
	passed('動かし直すと新しい申請になり、受け取りの答えが届かなくても、資格は 1 つで済む');

	// つながっている物がある間の、別の申請を断る。前の接続はそのまま
	const second = start_runner();
	await code_of(second);
	const other = await waiting();
	assert.equal(other.replaces, true);
	assert.equal((await decide(other.id, 'deny')).status, 200);
	assert.equal(await second.gone, 3);
	assert.match(second.said, /not connected \(denied\)/);
	assert.ok((await joins()).find((one) => one.id === again.id).connected);
	passed('断った申請は止まり、つながっている物には触らない');

	// 止めると取り下げる
	edge.caller = '198.51.100.7';
	const third = start_runner();
	await code_of(third);
	const given_up = await waiting();
	third.kill('SIGTERM');
	assert.equal(await third.gone, 0);
	assert.equal((await joins()).find((one) => one.id === given_up.id).state, 'cancelled');
	passed('待っている間に止めると、申請を取り下げる');

	// 入り口が Cc へ渡さない・混んでいる
	nexus.kill('SIGTERM');
	assert.equal(await nexus.gone, 0);
	const sockets = count('WS /federation/ws');
	edge.fault = () => edge.faults.shift();
	edge.faults = [302, 302, 302];
	const lost = start_runner();
	assert.equal(await lost.gone, 3);
	assert.match(lost.said, /answered HTTP 302, which is not the control/);
	assert.equal(count('WS /federation/ws'), sockets);
	edge.faults = [429, 503];
	const busy = start_runner();
	await code_of(busy);
	assert.match(busy.said, /HTTP 429/);
	assert.match(busy.said, /HTTP 503/);
	busy.kill('SIGTERM');
	assert.equal(await busy.gone, 0);
	edge.fault = null;
	passed('302 は接続と数えずに止まり、429 と 503 は間をあけて聞き直す');

	// 全部の記録とファイル
	const all = [...edge.secrets];
	const scan = (where, text) => { for (const secret of all) assert.ok(!text.includes(secret), `秘密が ${where} に出ている`); };
	scan('Cc の記録', logs.cc);
	scan('Nexus の記録', logs.nexus);
	for (const entry of readdirSync(dir, { recursive: true, withFileTypes: true })) if (entry.isFile()) scan(entry.name, readFileSync(join(entry.parentPath, entry.name), 'latin1'));
	assert.ok(!logs.cc.includes('203.0.113.9') && !logs.cc.includes('198.51.100.7'));
	passed('鍵・資格・相手の番地は、Cc と Nexus の記録・DB・設定のどこにも残らない');
} catch (failure) {
	console.error(`--- Cc\n${logs.cc}\n--- Nexus\n${logs.nexus}\n--- 入り口\n${edge.seen.join('\n')}`);
	throw failure;
} finally {
	control?.kill('SIGKILL');
	for (const link of edge.links) link.cut();
	edge_server.close();
	edge_server.closeAllConnections();
	await cernere.close();
	rmSync(dir, { recursive: true, force: true });
}
process.exit(0);
