// 通しの試験に使う Cernere。どちらも同じ形で使う: url・project (管制が名乗る project)・assertion() (管理者のログイン)・user_id()・stop()・start()・remove_admin()。
//   FakeCernere   この場で作った偽物。管制が使う 2 つの口 (/api/auth/login と /ws/project) の、使う分だけ
//   RealCernere   本物の Cernere (C++ 版) を、使い捨ての Postgres と Redis で動かす。利用者・組織・project は作り物。
//                 ログインは、ソフトウェアで作ったパスキーで本物の Cernere に入り、OIDC で認証の事実を受け取る。Cloudflare Access だけが偽物で、
//                 その事実を中継した assertion を、この場の鍵で署名して出す。鍵の公開先 (443) を /etc/hosts で同じ機械に向けるので、root が要る
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { createHash, createPublicKey, generateKeyPairSync, randomBytes, randomUUID, sign } from 'node:crypto';
import { appendFileSync, chmodSync, mkdirSync, openSync, readFileSync, writeFileSync } from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import net from 'node:net';
import { join, resolve } from 'node:path';

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const url64 = (bytes) => Buffer.from(bytes).toString('base64url');
const sha256 = (bytes) => createHash('sha256').update(bytes).digest();
// 空いている port。外へつなぐ側が勝手に使う範囲 (32768〜) を避け、同じ番号を二度出さない
const handed = new Set();
export async function free_port() {
	for (;;) {
		const port = 20_000 + (randomBytes(2).readUInt16BE() % 12_000);
		if (handed.has(port)) continue;
		handed.add(port);
		if (await new Promise((done) => { const probe = net.createServer().once('error', () => done(false)).listen(port, '127.0.0.1', () => probe.close(() => done(true))); })) return port;
	}
}

const kProject = 'concordia-e2e';
export const kPublicHost = 'cc.e2e.example';

class Base {
	project = { key: kProject, id: 'concordia-e2e-client', secret: randomBytes(16).toString('hex') };
	control_env() {
		return { CONCORDIA_WEB_PUBLIC_HOST: kPublicHost, CERNERE_URL: this.url, CONCORDIA_CERNERE_PROJECT_KEY: this.project.key, CONCORDIA_CERNERE_CLIENT_ID: this.project.id, CONCORDIA_CERNERE_CLIENT_SECRET: this.project.secret };
	}
}

// 1 通ずつの短い文だけを読み書きする WebSocket。1 つの枠に収まらない物は扱わない
function serve_socket(socket, key, on_text) {
	const accept = createHash('sha1').update(`${key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest('base64');
	socket.write(`HTTP/1.1 101 Switching Protocols\r\nupgrade: websocket\r\nconnection: Upgrade\r\nsec-websocket-accept: ${accept}\r\n\r\n`);
	const send = (text, opcode = 1) => {
		const body = Buffer.from(text);
		const head = body.length < 126 ? Buffer.from([0x80 | opcode, body.length]) : Buffer.from([0x80 | opcode, 126, body.length >> 8, body.length & 255]);
		socket.write(Buffer.concat([head, body]));
	};
	let held = Buffer.alloc(0);
	socket.on('error', () => {}).on('data', (data) => {
		held = Buffer.concat([held, data]);
		for (;;) {
			if (held.length < 2) return;
			let size = held[1] & 127;
			let at = 2;
			if (size === 126) { if (held.length < 4) return; size = held.readUInt16BE(2); at = 4; }
			if (held.length < at + 4 + size) return;
			const mask = held.subarray(at, at + 4);
			const body = Buffer.from(held.subarray(at + 4, at + 4 + size)).map((byte, i) => byte ^ mask[i % 4]);
			const opcode = held[0] & 15;
			held = held.subarray(at + 4 + size);
			if (opcode === 8) { socket.end(); return; }
			if (opcode === 9) send(body, 10);
			if (opcode === 1) on_text(String(body), send);
		}
	});
	return send;
}

export class FakeCernere extends Base {
	sessions = new Map();
	sockets = new Set();
	user = { userId: randomUUID(), organizationRole: 'owner', good: true };
	async open() {
		this.port = await free_port();
		this.url = `http://127.0.0.1:${this.port}`;
		return this.start();
	}
	async start() {
		this.server = http.createServer(async (ask, answer) => {
			const body = JSON.parse(Buffer.concat(await ask.toArray()).toString() || '{}');
			const good = ask.url === '/api/auth/login' && body.grant_type === 'project_credentials' && body.client_id === this.project.id && body.client_secret === this.project.secret;
			answer.writeHead(good ? 200 : 401, { 'content-type': 'application/json' }).end(JSON.stringify(good ? { accessToken: 'project-token', expiresIn: 3600 } : { error: 'no' }));
		}).on('upgrade', (ask, socket) => {
			if (ask.url !== '/ws/project?token=project-token') return socket.end('HTTP/1.1 401 Unauthorized\r\n\r\n');
			this.sockets.add(socket);
			serve_socket(socket, ask.headers['sec-websocket-key'], (text, send) => {
				const { type, request_id, action, payload } = JSON.parse(text);
				if (type !== 'module_request') return;
				const said = this.answer(action, payload);
				send(JSON.stringify(said ? { type: 'module_response', request_id, payload: said } : { type: 'error', request_id, code: 'unauthorized', message: 'no' }));
			})(JSON.stringify({ type: 'connected' }));
		}).listen(this.port, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		return this;
	}
	answer(action, payload) {
		const { good, ...user } = this.user;
		const session = { ...user, projectKey: this.project.key, organizationId: 'org', authTime: 1, amr: ['mfa'], expiresAt: Math.floor(Date.now() / 1000) + 3600 };
		if (action === 'login' && payload.assertion === 'alice' && good) {
			const enterpriseToken = `ces_${url64(randomBytes(32))}`;
			this.sessions.set(enterpriseToken, true);
			return { enterpriseToken, session };
		}
		return action === 'verify' && good && this.sessions.has(payload.enterpriseToken) ? session : null;
	}
	async assertion() { return 'alice'; }
	user_id() { return this.user.userId; }
	async remove_admin() { this.user.good = false; }
	async stop() {
		for (const socket of this.sockets) socket.destroy();
		this.sockets.clear();
		await new Promise((done) => this.server.close(done));
	}
	async close() { if (this.server.listening) await this.stop(); }
}

export class RealCernere extends Base {
	// build: cernere-server と cernere-migrate のあるフォルダ。migrations: Cernere の checkout の migrations
	// screens: 画面の口 (this.screens) も開く
	constructor(dir, { build, migrations, screens = false }) {
		super();
		this.with_screens = screens;
		this.dir = join(dir, 'cernere');
		this.build = resolve(build);
		this.migrations = resolve(migrations);
		mkdirSync(this.dir);
		for (const each of [dir, this.dir]) chmodSync(each, 0o711); // Postgres は別の利用者で動く
	}
	log(name) { return openSync(join(this.dir, `${name}.log`), 'a'); }
	spawn(name, command, args, options = {}) {
		const child = spawn(command, args, { cwd: this.dir, stdio: ['ignore', this.log(name), this.log(name)], ...options });
		child.gone = new Promise((done) => child.once('exit', (code, signal) => done(code ?? signal)));
		return child;
	}
	sql(text) { return execFileSync(join(this.pg_bin, 'psql'), [this.database, '-v', 'ON_ERROR_STOP=1', '-qtA'], { input: text, encoding: 'utf8' }).trim(); }

	async open() {
		// 使い捨ての Postgres と Redis
		this.pg_bin = execFileSync('sh', ['-c', 'ls -d /usr/lib/postgresql/*/bin | tail -1'], { encoding: 'utf8' }).trim();
		const [pg, redis] = [await free_port(), await free_port()];
		const data = join(this.dir, 'pg');
		mkdirSync(data);
		execFileSync('chown', ['postgres', data]);
		const postgres = this.postgres = (command, ...args) => ['runuser', ['-u', 'postgres', '--', join(this.pg_bin, command), ...args]];
		execFileSync(...postgres('initdb', '-D', data, '-A', 'trust', '-U', 'cernere'), { stdio: 'ignore', cwd: '/' });
		this.data = data;
		this.children = [this.spawn('postgres', ...postgres('postgres', '-D', data, '-p', String(pg), '-c', 'listen_addresses=127.0.0.1', '-c', 'unix_socket_directories=', '-c', 'fsync=off'), { cwd: '/' })];
		const redis_password = randomBytes(12).toString('hex');
		this.children.push(this.spawn('redis', 'redis-server', ['--port', String(redis), '--bind', '127.0.0.1', '--requirepass', redis_password, '--save', '', '--dir', this.dir]));
		this.database = `postgres://cernere@127.0.0.1:${pg}/postgres`;
		for (let tries = 0; ; ++tries) { try { this.sql('SELECT 1'); break; } catch (error) { if (tries > 60) throw error; await sleep(250); } }

		// Cloudflare Access のふり: 鍵を公開する https の口
		this.team = `e2e-${randomBytes(4).toString('hex')}.cloudflareaccess.com`;
		this.audience = sha256(this.team).toString('hex');
		this.access = generateKeyPairSync('rsa', { modulusLength: 2048 });
		this.ca = join(this.dir, 'access.pem');
		execFileSync('openssl', ['req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '2', '-subj', '/CN=access', '-addext', `subjectAltName=DNS:${this.team}`, '-keyout', join(this.dir, 'access.key'), '-out', this.ca], { stdio: 'ignore' });
		const place = `127.${100 + (randomBytes(1)[0] % 100)}.${randomBytes(1)[0]}.${1 + (randomBytes(1)[0] % 250)}`;
		const jwks = JSON.stringify({ keys: [{ ...createPublicKey(this.access.privateKey).export({ format: 'jwk' }), kid: 'e2e', alg: 'RS256', use: 'sig' }] });
		this.edge = https.createServer({ key: readFileSync(join(this.dir, 'access.key')), cert: readFileSync(this.ca) }, (ask, answer) => {
			this.jwks_reads = (this.jwks_reads ?? 0) + 1;
			answer.writeHead(ask.url === '/cdn-cgi/access/certs' ? 200 : 404, { 'content-type': 'application/json' }).end(jwks);
		}).listen(443, place);
		await new Promise((done, fail) => this.edge.once('listening', done).once('error', fail));
		this.hosts = `${place} ${this.team}\n`;
		appendFileSync('/etc/hosts', this.hosts);

		this.port = await free_port();
		this.url = `http://127.0.0.1:${this.port}`;
		const paseto = generateKeyPairSync('ed25519').privateKey.export({ format: 'jwk' });
		this.site = 'https://id.e2e.example';
		this.settings = {
			PATH: process.env.PATH, HOME: this.dir, LISTEN_HOST: '127.0.0.1', LISTEN_PORT: String(this.port), CERNERE_ENV: 'production', CERNERE_TRUSTED_PROXIES: '127.0.0.1,::1',
			DATABASE_URL: this.database, REDIS_URL: `redis://:${redis_password}@127.0.0.1:${redis}`, CERNERE_MIGRATIONS_SKIP: 'glab',
			JWT_SECRET: randomBytes(32).toString('hex'), CERNERE_SECRET_KEY: randomBytes(32).toString('base64'), CERNERE_PASETO_KID: 'e2e',
			CERNERE_PASETO_SECRET_KEY: Buffer.concat([Buffer.from(paseto.d, 'base64url'), Buffer.from(paseto.x, 'base64url')]).toString('base64'), CERNERE_PASETO_PUBLIC_KEY: Buffer.from(paseto.x, 'base64url').toString('base64'),
			FRONTEND_URL: this.site, CERNERE_PUBLIC_URL: this.site, WEBAUTHN_RP_ID: 'id.e2e.example', WEBAUTHN_ORIGINS: this.site, VESTIGIUM_LOGS_DIR: join(this.dir, 'vestigium'), LOG_DIR: join(this.dir, 'auth'),
			GITHUB_CLIENT_ID: 'e2e', GITHUB_CLIENT_SECRET: 'e2e', GITHUB_REDIRECT_URI: `${this.site}/github`, GOOGLE_CLIENT_ID: 'e2e', GOOGLE_CLIENT_SECRET: 'e2e', GOOGLE_REDIRECT_URI: `${this.site}/google`,
			SSL_CERT_FILE: this.ca,
		};
		if (this.with_screens) {
			const port = await free_port();
			this.screens = `http://127.0.0.1:${port}`;
			this.settings.CERNERE_WEB_PORT = String(port);
		}
		execFileSync(join(this.build, 'cernere-migrate'), [this.migrations], { env: this.settings, stdio: ['ignore', this.log('migrate'), this.log('migrate')] });
		await this.start();
		this.seed();
		return this;
	}
	async start() {
		this.server = this.spawn('server', join(this.build, 'cernere-server'), [], { env: this.settings });
		let gone;
		this.server.gone.then((code) => { gone = code; });
		for (let tries = 0; ; ++tries) {
			assert.ok(gone === undefined && tries < 480, `Cernere が始まらない (${gone}): ${this.dir}/server.log`);
			if ((await fetch(`${this.url}/health`).catch(() => null))?.ok) return this;
			await sleep(250);
		}
	}
	// 作り物の利用者・組織・project。本物の画面で管理者が登録する物を、使い捨ての DB に直に書く
	seed() {
		this.alice = randomUUID();
		this.organization = randomUUID();
		Object.assign(this, this.new_passkey());
		this.subject = randomUUID(); // Cloudflare の側の利用者の番号
		this.access_client = { id: `oidc-${randomBytes(8).toString('hex')}`, secret: randomBytes(16).toString('hex') };
		const definition = JSON.stringify({ project: { key: this.project.key, name: 'Concordia', description: '' } });
		this.sql(`CREATE EXTENSION IF NOT EXISTS pgcrypto;
			INSERT INTO users (id, login, display_name, role, access_status) VALUES ('${this.alice}', 'alice', 'Alice', 'admin', 'active');
			INSERT INTO passkeys (id, user_id, credential_id, public_key) VALUES (gen_random_uuid(), '${this.alice}', '${this.credential}', '${this.cose}');
			INSERT INTO managed_projects (key, storage_slug, name, client_id, client_secret_hash, schema_definition)
				VALUES ('${this.project.key}', 'concordia_e2e', 'Concordia', '${this.project.id}', crypt('${this.project.secret}', gen_salt('bf', 10)), '${definition}');
			INSERT INTO organizations (id, name, slug, created_by) VALUES ('${this.organization}', 'E2E', 'e2e', '${this.alice}');
			INSERT INTO organization_members (organization_id, user_id, role, joined_at) VALUES ('${this.organization}', '${this.alice}', 'owner', now() - interval '1 day');
			INSERT INTO oidc_clients (client_id, client_secret_hash, token_endpoint_auth_method, name, redirect_uris, scopes, created_by)
				VALUES ('${this.access_client.id}', crypt('${this.access_client.secret}', gen_salt('bf', 10)), 'client_secret_basic', 'Access', '["https://${this.team}/cdn-cgi/access/callback"]', '["openid"]', '${this.alice}');
			INSERT INTO enterprise_connections (project_key, organization_id, oidc_client_id, team_domain, audience, is_active, revision)
				VALUES ('${this.project.key}', '${this.organization}', '${this.access_client.id}', '${this.team}', '${this.audience}', true, gen_random_uuid());
			INSERT INTO enterprise_identities (project_key, subject_hash, user_id, revision) VALUES ('${this.project.key}', '${sha256(this.subject).toString('hex')}', '${this.alice}', gen_random_uuid());`);
	}
	new_passkey() {
		const passkey = generateKeyPairSync('ed25519');
		const cose = Buffer.concat([Buffer.from('a4010103272006215820', 'hex'), Buffer.from(passkey.publicKey.export({ format: 'jwk' }).x, 'base64url')]);
		return { passkey, credential: url64(randomBytes(32)), counter: 0, cose: `\\x${cose.toString('hex')}` };
	}
	// もう 1 人の管理者。返した物を passkey_login と prove に渡すと、その人になる
	add_admin(login) {
		const who = { id: randomUUID(), ...this.new_passkey() };
		this.sql(`INSERT INTO users (id, login, display_name, role, access_status) VALUES ('${who.id}', '${login}', '${login}', 'admin', 'active');
			INSERT INTO passkeys (id, user_id, credential_id, public_key) VALUES (gen_random_uuid(), '${who.id}', '${who.credential}', '${who.cose}');`);
		return who;
	}
	async call(path, { body, form, headers = {} } = {}) {
		const response = await fetch(this.url + path, {
			method: body || form ? 'POST' : 'GET', redirect: 'manual', headers: { origin: this.site, ...(body ? { 'content-type': 'application/json' } : {}), ...headers },
			...(body ? { body: JSON.stringify(body) } : form ? { body: new URLSearchParams(form) } : {}),
		});
		const text = await response.text();
		assert.ok(response.status < 400, `${path}: ${response.status} ${text.slice(0, 300)}`);
		return { headers: response.headers, body: text.startsWith('{') ? JSON.parse(text) : null };
	}
	// パスキーで Cernere に入る
	async passkey_login(who = this) {
		const { options, challengeOwner } = (await this.call('/api/auth/passkey/login-begin', { body: {} })).body;
		return (await this.call('/api/auth/passkey/login-finish', { body: { challengeOwner, response: this.touch(options.challenge, who) } })).body.accessToken;
	}
	// 取り返しのつかない操作の前の、パスキーでの確かめ
	async prove(action, resource, authorization, who = this) {
		const { options, ceremonyId } = (await this.call('/api/auth/action/begin', { body: { action, resource }, headers: { authorization } })).body;
		return (await this.call('/api/auth/action/finish', { body: { ceremonyId, response: this.touch(options.challenge, who) }, headers: { authorization } })).body.proof;
	}
	touch(challenge, who) {
		const client = Buffer.from(JSON.stringify({ type: 'webauthn.get', challenge, origin: this.site, crossOrigin: false }));
		const count = Buffer.alloc(4);
		count.writeUInt32BE(++who.counter);
		const authenticator = Buffer.concat([sha256('id.e2e.example'), Buffer.from([0x1d]), count]);
		const signature = sign(null, Buffer.concat([authenticator, sha256(client)]), who.passkey.privateKey);
		return { id: who.credential, rawId: who.credential, type: 'public-key', clientExtensionResults: {},
			response: { clientDataJSON: url64(client), authenticatorData: url64(authenticator), signature: url64(signature) } };
	}
	// Cloudflare Access が、Cernere のログインを受けて管制へ中継する assertion
	async assertion() {
		const authorization = `Bearer ${await this.passkey_login()}`;
		const callback = `https://${this.team}/cdn-cgi/access/callback`;
		const verifier = url64(randomBytes(32));
		const query = new URLSearchParams({ response_type: 'code', client_id: this.access_client.id, redirect_uri: callback, scope: 'openid', state: 's', nonce: 'n', code_challenge: url64(sha256(verifier)), code_challenge_method: 'S256' });
		const consent = new URL((await this.call(`/oidc/authorize?${query}`)).headers.get('location'));
		const request_id = consent.searchParams.get('request_id');
		assert.ok(request_id, String(consent));
		const approved = await this.call('/api/auth/oidc/approve', { body: { request_id }, headers: { authorization } });
		const code = new URL(approved.body.redirectTo).searchParams.get('code');
		const basic = Buffer.from(`${this.access_client.id}:${this.access_client.secret}`).toString('base64');
		const issued = await this.call('/oidc/token', { form: { grant_type: 'authorization_code', code, redirect_uri: callback, code_verifier: verifier }, headers: { authorization: `Basic ${basic}` } });
		const facts = JSON.parse(Buffer.from(issued.body.id_token.split('.')[1], 'base64url'));
		const now = Math.floor(Date.now() / 1000);
		const custom = Object.fromEntries(['amr', 'auth_time', 'cr_auth_revision', 'cr_user_id', 'cr_connection_revision'].map((name) => [name, facts[name]]));
		const signed = [{ alg: 'RS256', kid: 'e2e', typ: 'JWT' }, { iss: `https://${this.team}`, aud: [this.audience], type: 'app', sub: this.subject, iat: now, exp: now + 600, custom }].map((part) => url64(JSON.stringify(part))).join('.');
		return `${signed}.${url64(sign('RSA-SHA256', Buffer.from(signed), this.access.privateKey))}`;
	}
	// 組織から外す
	user_id() { return this.alice; }
	async remove_admin() { this.sql(`DELETE FROM organization_members WHERE user_id = '${this.alice}'`); }
	async stop() {
		const stopping = this.server; // 次に始めた物を、遅れて止めない
		if (!stopping) return;
		stopping.kill('SIGTERM');
		const late = setTimeout(() => stopping.kill('SIGKILL'), 15_000);
		await stopping.gone;
		clearTimeout(late);
	}
	async close() {
		await this.stop();
		if (this.children) execFileSync(...this.postgres('pg_ctl', 'stop', '-D', this.data, '-m', 'fast'), { stdio: 'ignore', cwd: '/' });
		for (const child of this.children ?? []) { child.kill('SIGTERM'); await Promise.race([child.gone, sleep(10_000)]); }
		this.edge?.close();
		if (this.hosts) writeFileSync('/etc/hosts', readFileSync('/etc/hosts', 'utf8').replace(this.hosts, ''));
	}
}
