// Domain: session-runs
// 通しの試験 (session_run_loop.mjs) で、管制とワーカーが話す外の相手のふり: Discord (REST と Gateway)、Slack (Web API と Socket Mode)、Notion、サービスの居場所を答える Excubitor。
// どれも 1 つの 127.0.0.1 の口で受ける。書かれた物は writes に、読まれた Notion の要求は notion_calls に残す。本物の宛先にはつながない。
import { createHash } from 'node:crypto';
import http from 'node:http';

const kGuild = '100000000000000001';
const kBot = '100000000000000009';

// 送る側だけの小さな WebSocket (文だけ・分けずに送る)
class Socket {
	constructor(raw, heard) {
		this.raw = raw;
		let rest = Buffer.alloc(0);
		raw.on('data', (part) => {
			rest = Buffer.concat([rest, part]);
			while (rest.length >= 2) {
				let size = rest[1] & 0x7f;
				let at = 2;
				if (size === 126) { if (rest.length < 4) return; size = rest.readUInt16BE(2); at = 4; } else if (size === 127) { if (rest.length < 10) return; size = Number(rest.readBigUInt64BE(2)); at = 10; }
				if (rest.length < at + 4 + size) return;
				const mask = rest.subarray(at, at + 4);
				const body = Buffer.from(rest.subarray(at + 4, at + 4 + size).map((byte, i) => byte ^ mask[i % 4]));
				const op = rest[0] & 0x0f;
				rest = rest.subarray(at + 4 + size);
				if (op === 1) heard(JSON.parse(body.toString()));
				else if (op === 9) this.frame(10, body);
				else if (op === 8) raw.end();
			}
		}).on('error', () => raw.destroy());
	}
	frame(op, body) {
		const head = body.length < 126 ? Buffer.from([0x80 | op, body.length]) : body.length < 65536 ? Buffer.from([0x80 | op, 126, body.length >> 8, body.length & 0xff]) : null;
		if (!head) throw new Error('長すぎる');
		this.raw.write(Buffer.concat([head, body]));
	}
	say(value) { this.frame(1, Buffer.from(JSON.stringify(value))); }
}

export class Products {
	constructor({ channels = [], pages = {}, actio = null } = {}) {
		Object.assign(this, { channels, pages, actio, writes: [], notion_calls: [], history: [], missed: [], sockets: new Set(), made: 0 });
	}
	static guild = kGuild;
	static flake(at, n = 0) { return String((BigInt(at) - 1420070400000n << 22n) + BigInt(n)); }
	async open() {
		this.server = http.createServer(async (ask, reply) => {
			const text = Buffer.concat(await ask.toArray()).toString();
			const [path, query = ''] = ask.url.split('?');
			let body = null;
			try { body = text ? JSON.parse(text) : null; } catch { body = Object.fromEntries(new URLSearchParams(text)); }
			const [status, value] = this.answer(ask, path, new URLSearchParams(query), body) ?? [404, { code: 0, message: 'e2e' }];
			if (status === 404) this.missed.push(`${ask.method} ${path}`);
			reply.writeHead(status, { 'content-type': 'application/json' }).end(value === null ? '' : JSON.stringify(value));
		}).on('upgrade', (ask, raw) => {
			const accept = createHash('sha1').update(`${ask.headers['sec-websocket-key']}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest('base64');
			raw.write(`HTTP/1.1 101 Switching Protocols\r\nupgrade: websocket\r\nconnection: Upgrade\r\nsec-websocket-accept: ${accept}\r\n\r\n`);
			this.sockets.add(raw.on('close', () => this.sockets.delete(raw)));
			if (ask.url.startsWith('/slack-socket')) {
				this.slack = new Socket(raw, (said) => { this.acked = [...(this.acked ?? []), said.envelope_id]; });
				this.slack.say({ type: 'hello', num_connections: 1, connection_info: { app_id: 'A1' } });
				return;
			}
			const gateway = new Socket(raw, (said) => {
				if (said.op === 1) gateway.say({ op: 11 });
				if (said.op === 2 || said.op === 6) {
					this.seq = 1;
					gateway.say({ op: 0, t: 'READY', s: 1, d: { session_id: 's', resume_gateway_url: this.socket_url, user: { id: kBot, bot: true }, application: { id: kBot } } });
					this.gateway = gateway;
				}
			});
			gateway.say({ op: 10, d: { heartbeat_interval: 30_000 } });
		}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		this.url = `http://127.0.0.1:${this.port}`;
		this.socket_url = `ws://127.0.0.1:${this.port}/`;
		return this;
	}
	close() { for (const raw of this.sockets) raw.destroy(); this.server.closeAllConnections(); this.server.close(); }
	// 管制に渡す設定
	control_env() {
		return {
			CONCORDIA_DISCORD_ENABLED: '1', CONCORDIA_DISCORD_TOKEN: 'e2e-discord', CONCORDIA_DISCORD_CONTROL_CHANNEL_ID: this.channels[0].id, CONCORDIA_DISCORD_GATEWAY: '1', CONCORDIA_DISCORD_GUILD_ID: kGuild,
			CONCORDIA_DISCORD_GATEWAY_URL: this.socket_url, CONCORDIA_DISCORD_API_BASE: `${this.url}/discord`,
			CONCORDIA_SLACK_ENABLED: '1', CONCORDIA_SLACK_SOCKET_MODE: '1', CONCORDIA_SLACK_BOT_TOKEN: 'xoxb-e2e', CONCORDIA_SLACK_APP_TOKEN: 'xapp-e2e', CONCORDIA_SLACK_CHANNEL_ID: 'C00000001', CONCORDIA_SLACK_API_BASE: `${this.url}/slack`,
			CONCORDIA_EXCUBITOR_URL: `${this.url}/excubitor`,
		};
	}
	answer(ask, path, query, body) {
		if (path.startsWith('/discord/')) return this.discord(ask.method, path.slice('/discord'.length), query, body);
		if (path.startsWith('/slack/')) return this.slack_api(path.slice('/slack/'.length), body);
		if (path.startsWith('/v1/')) return this.notion(ask, path.slice('/v1/'.length), body);
		if (path === '/excubitor/api/v1/services/actio' && this.actio) return [200, { code: 'actio', state: 'running', port: this.actio.port, catalog_snapshot: { port: this.actio.port } }];
		if (path === '/upload') return [200, { ok: true }];
		if (path === '/excubitor/api/v1/services') return [200, { services: [] }];
		return null;
	}
	discord(method, path, query, body) {
		const parts = path.split('/').slice(1);
		if (path === '/users/@me') return [200, { id: kBot, bot: true }];
		if (path === `/guilds/${kGuild}`) return [200, { id: kGuild, owner_id: '1', roles: [{ id: kGuild, name: '@everyone', permissions: '66560' }] }];
		if (path === `/guilds/${kGuild}/members/${kBot}`) return [200, { user: { id: kBot }, roles: [] }];
		if (path === `/guilds/${kGuild}/channels`) return [200, this.channels];
		if (path.endsWith('/threads/active')) return [200, { threads: [] }];
		if (path.endsWith('/threads/archived/public')) return [200, { threads: [], has_more: false }];
		if (parts[0] !== 'channels') return null;
		const channel = this.channels.find((each) => each.id === parts[1]);
		if (!channel) return null;
		if (parts.length === 2) return [200, { guild_id: kGuild, ...channel }];
		if (method === 'GET' && parts.length === 4) {
			const found = this.history.find((each) => each.id === parts[3]);
			return found ? [200, found] : null;
		}
		if (method === 'GET') return [200, this.history.filter((each) => each.channel_id === channel.id && (!query.get('before') || BigInt(each.id) < BigInt(query.get('before')))).reverse()];
		if (parts[4] === 'reactions') return this.writes.push({ to: 'discord', op: 'react', channel: channel.id, message: parts[3] }), [204, null];
		if (parts.at(-1) === 'threads') {
			const thread = { id: Products.flake(Date.now(), ++this.made), type: 11, name: body.name, parent_id: channel.id };
			this.channels.push(thread);
			this.writes.push({ to: 'discord', op: 'thread', channel: channel.id, id: thread.id });
			return [201, { guild_id: kGuild, ...thread }];
		}
		const id = method === 'PATCH' ? parts[3] : Products.flake(Date.now(), 500 + ++this.made);
		this.writes.push({ to: 'discord', op: method === 'PATCH' ? 'edit' : 'send', channel: channel.id, id, body });
		return [200, { ...body, id, channel_id: channel.id, author: { id: kBot, bot: true } }];
	}
	// 人の投稿。Gateway から届き、読み直しても同じ物が返る
	post(channel_id, content, { at = Date.now(), author = '300000000000000001', live = true } = {}) {
		const message = { id: Products.flake(at, ++this.made), guild_id: kGuild, channel_id, content, author: { id: author, username: 'e2e' }, member: { roles: [] }, attachments: [], mentions: [], type: 0, edited_timestamp: null };
		this.history.push(message);
		if (live) this.gateway.say({ op: 0, t: 'MESSAGE_CREATE', s: ++this.seq, d: message });
		return message.id;
	}
	slack_api(name, body) {
		if (name === 'apps.connections.open') return [200, { ok: true, url: `ws://127.0.0.1:${this.port}/slack-socket` }];
		if (name === 'auth.test') return [200, { ok: true, team_id: 'T1', user_id: 'UBOT', bot_id: 'B1' }];
		this.writes.push({ to: 'slack', op: name, body });
		if (name === 'files.getUploadURLExternal') return [200, { ok: true, upload_url: `${this.url}/upload`, file_id: 'F1' }];
		return [200, { ok: true, channel: body?.channel ?? 'C1', ts: `90.${this.writes.length}` }];
	}
	slack_event(event, id = `Ev${++this.made}`) { this.slack.say({ type: 'events_api', envelope_id: `env-${id}`, accepts_response_payload: false, payload: { type: 'event_callback', team_id: 'T1', event_id: id, event } }); }
	// ページは {id: {title, text}}。共有していないページは 404
	notion(ask, path, body) {
		this.notion_calls.push({ path, token: ask.headers.authorization });
		const page = this.pages[path.split('/')[1]?.replaceAll('-', '')];
		if (path.startsWith('pages/') && page) return [200, { object: 'page', id: path.split('/')[1], url: `https://www.notion.so/${path.split('/')[1]}`, properties: { title: { type: 'title', title: [{ plain_text: page.title }] } }, parent: { type: 'workspace', workspace: true } }];
		if (path.startsWith('blocks/') && page) return [200, { results: page.text.split('\n').map((line, i) => ({ object: 'block', id: `${i}`.padStart(32, '0'), type: 'paragraph', has_children: false, paragraph: { rich_text: [{ type: 'text', plain_text: line }] } })), has_more: false, next_cursor: null }];
		if (path === 'search') return [200, { results: [], has_more: false, next_cursor: null, asked: body }];
		return [404, { object: 'error', status: 404, code: 'object_not_found' }];
	}
}
