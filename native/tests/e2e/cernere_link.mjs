// Domain: web-access
// Cernere への自動接続の通しの試験 (spec/feature/cernere-link.md)。手で動かす。CTest には入れていない。root が要る (cernere.mjs)。
//   node native/tests/e2e/cernere_link.mjs --concordia <concordia> --cernere <cernere-server のフォルダ> --migrations <Cernere の migrations>
// 本物: Cc と Cernere (どちらも別のプロセス)、Postgres、Redis、パスキーの検証。資格情報は 1 つも手で置かない。
// 偽物: ブラウザ (この試験。転送・Cookie・Cernere の画面の自動の送信だけをまねる)、パスキーの機械 (ソフトウェア)、トンネル (見出しだけ)。
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash, randomBytes, randomUUID } from 'node:crypto';
import { mkdtempSync, readFileSync, readdirSync, rmSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { RealCernere, free_port, kPublicHost } from './cernere.mjs';

const option = (name) => resolve(process.argv[process.argv.indexOf(`--${name}`) + 1]);
const dir = mkdtempSync(join(tmpdir(), 'cc-link-e2e-'));
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const passed = (what) => console.log(`ok - ${what}`);
async function until(what, check, ms = 20_000) {
	for (const end = Date.now() + ms; Date.now() < end; await sleep(50)) { const value = await check(); if (value) return value; }
	throw new Error(`時間切れ: ${what}`);
}

const cernere = await new RealCernere(dir, { build: option('cernere'), migrations: option('migrations'), screens: true }).open();
const [port, front, federation, ask_port, ws_port] = await Promise.all([1, 2, 3, 4, 5].map(free_port));
const kEntrance = 'nexus.e2e.example'; // 拠点がつなぐ公開の名前
// 手で書く Cernere の設定は、公開の名前と Cernere の場所だけ。暗号化の鍵も、Cc が最初の起動で自分で作る
const env = { PATH: process.env.PATH, CONCORDIA_MODE: 'org', CONCORDIA_PORT: String(port), CONCORDIA_DB_PATH: join(dir, 'cc.db'), CONCORDIA_DB_CREATE: '1', CONCORDIA_LOCAL_SECRETS_DIR: join(dir, 'keys'),
	CONCORDIA_WEB_PUBLIC_HOST: kPublicHost, CONCORDIA_CERNERE_OWNER_ID: cernere.alice, CERNERE_URL: cernere.url, CONCORDIA_FRONT_URL: 'https://front.e2e.example', CONCORDIA_FRONT_PORT: String(front),
	CONCORDIA_FEDERATION_LISTEN: '1', CONCORDIA_FEDERATION_LISTEN_PORT: String(federation), CONCORDIA_FEDERATION_ENTRANCE_URL: `https://${kEntrance}`, CONCORDIA_FEDERATION_ENTRANCE_PORT: String(ask_port), CONCORDIA_FEDERATION_ENTRANCE_WS_PORT: String(ws_port), CONCORDIA_DECLARATIVE_UI: '1' };
let said = '';
let all_said = '';
let cc;
function run(more = {}) {
	said = '';
	const child = spawn(option('concordia'), [], { cwd: dir, env: Object.fromEntries(Object.entries({ ...env, ...more }).filter(([, value]) => value !== null)), stdio: ['ignore', 'ignore', 'pipe'] });
	child.stderr.on('data', (text) => { said += text; all_said += text; });
	child.gone = new Promise((done) => child.once('exit', done));
	return child;
}
async function up(more) {
	cc = run(more);
	await until('起動', async () => { assert.equal(cc.exitCode, null, said); return fetch(`http://127.0.0.1:${port}/v1/health`).then((a) => a.ok, () => false); });
}
async function down() { cc.kill('SIGTERM'); await cc.gone; }
const front_open = () => fetch(`http://127.0.0.1:${front}/`).then(() => true, () => false);
const join_open = () => Promise.all([federation, ask_port, ws_port].map((at) => fetch(`http://127.0.0.1:${at}/`).then(() => true, () => false)));
const post = (at, path, headers, body) => new Promise((done, fail) => http.request({ host: '127.0.0.1', port: at, method: 'POST', path, headers: { 'content-type': 'application/json', ...headers } }, async (answer) => done({ status: answer.statusCode, body: Buffer.concat(await answer.toArray()).toString() })).on('error', fail).end(JSON.stringify(body)));
const rows = () => cernere.sql(`SELECT key || ' ' || is_active || ' ' || credential_generation FROM managed_projects WHERE schema_definition ? 'connected_host'`).split('\n').filter(Boolean);

// 人のブラウザ。Cc の Cookie と、Cernere へのログインを持つ
const seen = []; // ブラウザが開いたアドレスの全部
let callers = 0;
class Browser {
	jar = new Map();
	address = `192.0.2.${++callers}`; // トンネルの向こうの、この人の番地
	cookie() { return [...this.jar].map(([name, value]) => `${name}=${value}`).join('; '); }
	cc(path, { method = 'GET', headers = {}, page = true } = {}) {
		if (page) seen.push(`https://${kPublicHost}${path}`);
		const own = { host: kPublicHost, 'cf-connecting-ip': this.address, 'cf-ray': 'e2e', ...(page ? { accept: 'text/html', 'sec-fetch-mode': 'navigate', 'sec-fetch-dest': 'document' } : { accept: '*/*', 'sec-fetch-mode': 'cors' }), ...(this.jar.size ? { cookie: this.cookie() } : {}) };
		return new Promise((done, fail) => {
			const ask = http.request({ host: '127.0.0.1', port, method, path, headers: { ...own, ...headers } }, async (answer) => {
				for (const line of answer.headers['set-cookie'] ?? []) {
					assert.match(line, /^__Host-[a-z-]+=.*; Path=\/; Max-Age=\d+; Secure; HttpOnly; SameSite=Lax$/);
					const [pair] = line.split(';');
					const at = pair.indexOf('=');
					if (line.includes('Max-Age=0;')) this.jar.delete(pair.slice(0, at)); else this.jar.set(pair.slice(0, at), pair.slice(at + 1));
				}
				done({ status: answer.statusCode, headers: answer.headers, body: Buffer.concat(await answer.toArray()).toString() });
			}).on('error', fail);
			ask.on('upgrade', (answer, socket) => { socket.destroy(); done({ status: 101 }); });
			ask.end();
		});
	}
	async sign_in(who = cernere) { this.who = who; this.token = `Bearer ${await cernere.passkey_login(who)}`; return this; }
	// Cernere の画面の中身を求める (native/web/js/screen.js と同じ送り方)
	async screen(address, operation, proof) {
		const url = new URL(address);
		assert.equal(url.origin, cernere.site);
		const answer = await fetch(`${cernere.screens}/screen${url.pathname}${url.search}`, { method: 'POST', body: new URLSearchParams(operation ? { do: operation } : {}),
			headers: { ...(this.token ? { authorization: this.token } : {}), ...(proof ? { 'x-cernere-action-proof': proof } : {}) } });
		const text = await answer.text();
		return { status: answer.status, text, json: text.startsWith('{') ? JSON.parse(text) : null };
	}
	// Cc のページを開き、Cernere の画面に着くまで進む
	async to_cernere(path = '/fronts') {
		this.jar.delete('__Host-cc-entered'); // 15 秒で消える印。待たずに消す
		const first = await this.cc(path);
		assert.equal(first.status, 303, first.body);
		assert.equal(first.headers.location, `/auth/cernere/login?${new URLSearchParams({ to: path })}`);
		const second = await this.cc(first.headers.location);
		assert.equal(second.status, 303, second.body);
		seen.push(second.headers.location);
		return second.headers.location;
	}
	// Cernere の画面で操作し、戻り先を受ける
	async press(address, operation) {
		let answer = await this.screen(address, operation);
		if (answer.status === 428) answer = await this.screen(address, operation, await cernere.prove(answer.json.action, answer.json.resource, this.token, this.who));
		assert.equal(answer.status, 200, answer.text);
		const back = new URL(answer.json.go);
		assert.equal(back.origin + back.pathname, `https://${kPublicHost}/auth/cernere/callback`);
		return back.pathname + back.search;
	}
	// 押すものが無い画面は、ブラウザがそのまま進む
	async pass(address) {
		const { text } = await this.screen(address);
		assert.match(text, /data-now/);
		assert.doesNotMatch(text, /value="(re)?link"/);
		return this.press(address, 'approve');
	}
	async arrive(back, to = '/fronts') {
		const done = await this.cc(back);
		assert.equal(done.status, 303, done.body);
		assert.equal(done.headers.location, to);
		const page = await this.cc(to);
		assert.equal(page.status, 200, page.body.slice(0, 300));
	}
}
const secrets = () => [...new Set(seen.flatMap((address) => [...address.matchAll(/(?:scc_|cop_)[\w-]{43}/g)].map((found) => found[0])))];

try {
    const pageOnly = process.argv.includes('--owner-page');
    if (pageOnly) {
        await cernere.stop();
        const pin = { issuer: cernere.site, userId: cernere.alice, host: kPublicHost, tenantKind: 'personal', tenantId: cernere.alice };
        cernere.settings.CERNERE_CONNECT_CONCORDIA_PIN = JSON.stringify(pin);
        await cernere.start();
        const approval = { ...pin, scope: 'cc:screen:fronts', expiresAt: Math.floor(Date.now() / 1000) + 600 };
        for (const bad of [{ scope: 'operator:identity' }, { host: 'another.example' }, { issuer: 'http://id.example' },
                           { userId: randomUUID() }, { tenantId: randomUUID() }, { expiresAt: 1 }, { extra: true }]) {
            const child = run({ CONCORDIA_CERNERE_SCREEN_APPROVAL: JSON.stringify({ ...approval, ...bad }) });
            assert.equal(await child.gone, 2);
        }
        env.CONCORDIA_CERNERE_SCREEN_APPROVAL = JSON.stringify(approval);
        passed('invalid, mismatched, expired and expanded page approvals refused');
    }
	// ── 設定 ──
	for (const more of [{ CONCORDIA_LOCAL_SECRETS_DIR: null }, { CONCORDIA_LOCAL_SECRETS_DIR: null, CONCORDIA_SECRET_KEY: 'a', CONCORDIA_DB_PATH: null, CONCORDIA_FRONT_URL: null, CONCORDIA_FRONT_PORT: null }, ...[{ CONCORDIA_CERNERE_CLIENT_ID: 'half' }, { CERNERE_URL: null }, { CERNERE_URL: 'http://id.e2e.example' }].map((more) => ({ CONCORDIA_LOCAL_SECRETS_DIR: null, CONCORDIA_SECRET_KEY: 'a', ...more }))]) {
		const child = run({ CONCORDIA_DB_PATH: join(dir, 'refused.db'), ...more });
		assert.equal(await child.gone, 2, said);
	}
	passed('設定が足りない・途中まで・暗号化しない経路なら、起動しない');

	// ── つながる前 ──
	await up();
	const stranger = new Browser();
	for (const [path, more] of [['/v1/health', {}], ['/', { headers: { 'cf-access-jwt-assertion': 'x' } }], ['/v1/github/webhook', { method: 'POST' }], ['/hooks/line/a', { method: 'POST' }], ['/v1/projection', {}], ['/ui', {}], ['/ui/declarations.json', {}], ['/auth/cernere/other', {}]]) {
		const answer = await stranger.cc(path, { page: false, ...more });
		assert.deepEqual([answer.status, answer.body], [401, 'Cernere につながるまで、外からは開けません'], path);
	}
	const upgrade = await stranger.cc('/ws', { page: false, headers: { connection: 'Upgrade', upgrade: 'websocket', 'sec-websocket-key': randomBytes(16).toString('base64'), 'sec-websocket-version': '13' } });
	assert.equal(upgrade.status, 401);
	assert.equal(await front_open(), false);
	assert.deepEqual(await join_open(), [false, false, false]);
	assert.equal((await fetch(`http://127.0.0.1:${port}/v1/health`)).status, 200);
	passed('つながる前に外から見えるのは、ログインへの転送だけ。ほかの口は開かず、手元は今のまま');

	// ── つなげない人 ──
	const address = await stranger.to_cernere();
	assert.equal((await stranger.screen(address)).status, 401); // Cernere にログインしていない
	assert.equal((await stranger.screen(address, 'link')).status, 401);
	cernere.sql(`UPDATE users SET role = 'general' WHERE id = '${cernere.alice}'`);
	const member = await new Browser().sign_in();
	const refused = await member.screen(await member.to_cernere(), 'link');
	assert.equal(refused.status, 403);
	assert.match(refused.text, /管理者だけが使えます/);
	cernere.sql(`UPDATE users SET role = 'admin' WHERE id = '${cernere.alice}'`);
	assert.deepEqual(rows(), []);
	passed('通りすがりの人と、管理者でない人のログインでは、何も登録されない');

    if (pageOnly) {
    const other=await new Browser().sign_in(cernere.add_admin('bob'));
    assert.equal((await other.screen(await other.to_cernere(),'link')).status,403);
    assert.deepEqual(rows(),[]);
    const actor=await new Browser().sign_in(cernere);
    const back=await actor.press(await actor.to_cernere(),'link');
    assert.equal((await new Browser().cc(back)).status,400);
    const verdict=await actor.cc(back);
    passed('callback status '+verdict.status);
    assert.equal(verdict.status,303);
    assert.equal(rows().length,1);
    assert.equal(cernere.sql("SELECT count(*) FROM concordia_registration_reservation"),'1');
    assert.equal(actor.jar.has('__Host-cc-sso'),true);
    const db=new DatabaseSync(join(dir,'cc.db'),{readOnly:true});
    const count=table=>db.prepare('SELECT count(*) AS n FROM '+table).get().n;
    assert.equal(count('cernere_link'),1);
    assert.equal(count('cernere_pending'),0);
    db.close();
    const page=await actor.cc('/fronts');
    passed('fronts HTTP '+page.status);
    assert.equal(page.status,200);
    assert.ok(page.body.includes('<html'));
    assert.equal((await actor.cc('/')).headers.location,'/fronts');
    for (const path of ['/fronts/authorize','/fronts?x=1','/v1/projection','/v1/admin/fronts','/joins','/v1/admin/federation-joins']) {
        assert.equal((await actor.cc(path,{page:false})).status,403);
    }
    assert.equal((await actor.cc('/fronts',{method:'POST'})).status,403);
    assert.equal((await actor.cc('/fronts',{headers:{'x-concordia-admin-token':'none'}})).status,403);
    assert.equal(await front_open(),true);
    assert.deepEqual(await join_open(),[true,true,true]);
    const wsStatus = (headers) => new Promise((resolve, reject) => {
        const req=http.request({host:'127.0.0.1', port:ws_port, path:'/federation/ws', headers:{host:kEntrance,...headers}},
            res=>{res.resume();resolve(res.statusCode);});
        req.on('upgrade',(_,socket)=>{socket.destroy();reject(new Error('unexpected upgrade'));});
        req.on('error',reject);
        req.end();
    });
    const upgrade={connection:'Upgrade',upgrade:'websocket','sec-websocket-key':randomBytes(16).toString('base64'),'sec-websocket-version':'13'};
    assert.equal(await wsStatus({}),404);
    assert.equal(await wsStatus(upgrade),403);
    assert.equal(await wsStatus({...upgrade,'cf-connecting-ip':'192.0.2.1'}),401);
    assert.equal(await wsStatus({...upgrade,origin:'https://another.example'}),404);
    passed('configured loopback listeners only after link, WS 404/403/401 without credentials, no join');
    passed('page-only role, cross-route, POST, data, extra auth and listener checks');
    const old=actor.cookie();
    const user2=await new Browser().sign_in();
    await user2.arrive(await user2.pass(await user2.to_cernere()));
    assert.equal((await actor.cc('/fronts',{page:false})).status,401);
    assert.ok(!all_said.includes(old));
    passed('second owner login replaces old socket');
    await cernere.stop();
    const lost=await user2.cc('/fronts',{page:false});
    assert.ok([401,503].includes(lost.status));
    assert.equal((await user2.cc('/fronts',{page:false})).status,401);
    passed('Cr outage denied and old handle invalidated');
    } else {
	// ── 偽の Cc ──
	const admin = await new Browser().sign_in();
	const real = new URL(await admin.to_cernere());
	for (const host of ['cc.evil.example', 'id.e2e.example', 'e2e.example', `${kPublicHost}:8443`, `${kPublicHost}@evil.example`, '127.0.0.1']) {
		const fake = new URL(real);
		fake.searchParams.set('host', host);
		assert.equal((await admin.screen(String(fake), 'link')).status, 400, host);
	}
	// よその人が始めたログインのアドレスを、管理者に開かせて押させる。番号は本物の Cc へ戻り、管理者のブラウザには始めた控えが無い
	const planted = await new Browser().to_cernere();
	const answered = await admin.press(planted, 'link');
	assert.equal((await new Browser().cc(answered)).status, 400);
	assert.deepEqual(rows(), []);
	passed('別の名前へは戻さず、人に開かせたログインでは、つながらない');

	// ── 最初のログイン ──
	const shown = await admin.screen(String(real));
	assert.ok(shown.text.includes(kPublicHost) && /value="link"/.test(shown.text) && !/data-now/.test(shown.text));
	const back = await admin.press(String(real), 'link');
	assert.deepEqual(rows(), []); // 押しただけでは、まだ登録されない
	assert.equal((await new Browser().cc(back)).status, 400); // 番号を見た別のブラウザ
	await admin.arrive(back);
	assert.equal(rows().length, 1);
	assert.match(rows()[0], /^concordia-[0-9a-f]{10} true \d+$/);
	await until('個人の画面の口', front_open);
	assert.deepEqual(await join_open(), [true, true, true]);
	for (const [who, status] of [[admin, 200], [new Browser(), 401]]) assert.equal((await who.cc('/ui/declarations.json', { page: false })).status, status);
	passed('管理者が 1 回押すと、登録・鍵の受け取り・ログインが済み、起動し直さずに、ほかの口も開く');
	const challenge = () => createHash('sha256').update(randomBytes(32).toString('base64url')).digest('base64url');
	const asked = await post(ask_port, '/federation/join', { host: kEntrance, 'cf-connecting-ip': '203.0.113.9' }, { contract: 'cc-federation-join/1', siteId: 'site', name: 'site', platform: 'linux', version: '1', scope: 'connect', pollChallenge: challenge(), claimChallenge: challenge() });
	assert.equal(asked.status, 201, asked.body);
	const { join: join_id, code } = JSON.parse(asked.body);
	const decide = (who, verb) => post(port, `/v1/admin/federation-joins/${join_id}/${verb}`, { host: kPublicHost, 'cf-connecting-ip': who.address, cookie: who.cookie(), origin: `https://${kPublicHost}`, 'sec-fetch-site': 'same-origin' }, verb === 'approve' ? { code } : {});
	const decides = async (who) => JSON.parse((await who.cc('/v1/admin/federation-joins', { page: false })).body).decides;
	const only_the_linker = async (who) => { for (const verb of ['approve', 'deny', 'revoke']) { const told = await decide(who, verb); assert.deepEqual([told.status, JSON.parse(told.body).error], [403, 'owner_only'], verb); } };
	assert.equal((await decide(new Browser(), 'approve')).status, 401);
	const bob = await new Browser().sign_in(cernere.add_admin('bob')); // 番号を知っている、別の管理者
	await bob.arrive(await bob.pass(await bob.to_cernere('/joins')), '/joins');
	assert.deepEqual([await decides(admin), await decides(bob)], [true, false]);
	await only_the_linker(bob);
	const approved = await decide(admin, 'approve');
	assert.equal(approved.status, 200, approved.body);
	await only_the_linker(bob);
	passed('拠点からの申請を認める・断る・取り消すのは、最初につないだ本人だけ。別の管理者は、番号が合っていてもできない');
	assert.equal((await admin.cc(back)).status, 400); // もう一度開いても、控えは使い終わっている
	passed('使い終わった番号は、もう使えない');

	// ── 2 回目から ──
	const second = await new Browser().sign_in();
	await second.arrive(await second.pass(await second.to_cernere('/fronts?view=1')), '/fronts?view=1');
	assert.equal(rows().length, 1);
	const outside = new Browser();
	assert.equal((await outside.cc('/v1/health', { page: false })).status, 401);
	passed('2 回目からは押すものが無く、ログインだけで入る');

	// ── 秘密の置き場所 ──
	const db = new DatabaseSync(join(dir, 'cc.db'), { readOnly: true });
	const kept = db.prepare('SELECT * FROM cernere_link').all();
	db.close();
	assert.equal(kept.length, 1);
	assert.match(kept[0].client_secret, /^enc:v1:/);
	const codes = secrets();
	assert.ok(codes.length === 4);
	const cookies = [admin, bob, second].map((who) => decodeURIComponent(who.jar.get('__Host-cc-sso')));
	assert.ok(cookies.every((cookie) => cookie.startsWith('cop_')));
	const written = all_said + readdirSync(cernere.dir).filter((name) => name.endsWith('.log')).map((name) => readFileSync(join(cernere.dir, name), 'utf8')).join('\n') + cernere.sql('SELECT params FROM operation_logs');
	for (const secret of [...codes, ...cookies]) assert.ok(!written.includes(secret));
	assert.ok(!seen.join('\n').includes('ecret'));
	assert.ok(!written.includes('clientSecret') && !written.includes('client_secret'));
	passed('鍵は暗号化して置かれ、鍵も番号も、記録とアドレスに残らない');

	// ── 起動し直し・Cernere の停止 ──
	await down();
	await up();
	assert.equal((await admin.cc('/fronts')).status, 200);
	assert.equal(await front_open(), true);
	await cernere.stop();
	await until('Cernere が無ければ断る', async () => (await admin.cc('/fronts')).status === 503);
	assert.equal((await new Browser().cc('/auth/cernere/login')).status, 503);
	await cernere.start();
	await until('戻る', async () => (await admin.cc('/fronts')).status === 200);
	passed('起動し直してもつながったまま。Cernere が止まっている間は誰も入れず、戻れば同じログインで入れる');

	// ── つなぎ直し ──
	const before = rows()[0];
	await down();
	await up({ CONCORDIA_LOCAL_SECRETS_DIR: null, CONCORDIA_SECRET_KEY: randomBytes(32).toString('base64') }); // 鍵をなくした
	assert.equal(await front_open(), false);
	let again = await bob.to_cernere();
	assert.match((await bob.screen(again)).text, /value="relink"/);
	assert.equal((await bob.screen(again, 'link')).status, 409);
	assert.equal((await bob.screen(again, 'relink')).status, 428); // パスキーが要る
	await bob.arrive(await bob.press(again, 'relink'));
	assert.equal(rows().length, 1);
	assert.equal(rows()[0].split(' ')[0], before.split(' ')[0]);
	assert.notEqual(rows()[0], before);
	passed('鍵をなくしたら、次のログインでパスキーを確かめてつなぎ直す。登録は 1 つのまま');
	assert.deepEqual([await decides(admin), await decides(bob)], [true, false]);
	await only_the_linker(bob);
	assert.equal((await decide(admin, 'revoke')).status, 200);
	passed('別の管理者がつなぎ直しても、本人は変わらない');

	cernere.sql(`UPDATE managed_projects SET is_active = false WHERE schema_definition ? 'connected_host'`);
	await until('止めた登録に気付く', async () => (await admin.cc('/fronts')).status === 303, 90_000);
	again = await admin.to_cernere();
	assert.match((await admin.screen(again)).text, /value="link"/);
	await admin.arrive(await admin.press(again, 'link'));
	assert.equal(rows().length, 1);
	assert.match(rows()[0], / true /);
	passed('Cernere で登録を止めると入れなくなり、次のログインで、同じ登録が新しい鍵で戻る');

	// ── 人の取り消し ──
	cernere.sql(`UPDATE users SET role = 'general' WHERE id = '${cernere.alice}'`);
	assert.equal((await admin.cc('/fronts', { page: false })).status, 401);
	const late = await new Browser().sign_in();
	assert.equal((await late.screen(await late.to_cernere())).status, 403);
	passed('管理者でなくなった人は、次の要求から入れない');
    }
} catch (error) {
	console.error(said.slice(-3000));
	throw error;
} finally {
	cc?.kill('SIGTERM');
	await cc?.gone;
	await cernere.close();
	if (!process.env.KEEP) rmSync(dir, { recursive: true, force: true });
}
console.log('全部通った');
