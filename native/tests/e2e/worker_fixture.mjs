// Domain: session-runs
import { execFileSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, readlinkSync } from 'node:fs';
import { join } from 'node:path';
import tls from 'node:tls';
import net from 'node:net';

// ワーカーの口に直に頼む
export async function ask_worker(path, ask) {
	const socket = net.connect(path);
	socket.setEncoding('utf8');
	let line = '';
	socket.write(`${JSON.stringify({ contract: 'cc-worker-door/1', ...ask })}\n`);
	for await (const part of socket) line += part;
	const answer = JSON.parse(line);
	return { status: answer.status, body: JSON.parse(answer.body) };
}

// 公開の入り口のふり (トンネルや CloudFront): TLS をここで終わらせて、中の口へ平文で渡す。sockets を false にすると、WebSocket だけを通さない
export class Entrance {
	constructor(dir, target, sockets) { this.dir = dir; this.target = target; this.lines = new Set(); this.up = true; this.sockets = sockets; this.calls = 0; this.upgrades = 0; }
	async open() {
		this.ca = join(this.dir, 'entrance.pem');
		const key = join(this.dir, 'entrance.key');
		execFileSync('openssl', ['req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '2', '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost', '-keyout', key, '-out', this.ca], { stdio: 'ignore' });
		this.server = tls.createServer({ key: readFileSync(key), cert: readFileSync(this.ca) }, (near) => {
			near.on('error', () => {});
			if (!this.up) return near.destroy();
			near.once('data', (head) => {
				const line = head.toString('ascii', 0, Math.min(head.length, 100)).split('\r')[0];
				const upgrade = /^GET \/worker\/(?:concordia_worker_[a-z0-9_]+\/)?ws /.test(line);
				if (/^POST \/worker\/concordia_worker_[a-z0-9_]+\/call /.test(line)) this.calls += 1;
				if (upgrade && !this.sockets) return near.end('HTTP/1.1 403 Forbidden\r\ncontent-length: 0\r\nconnection: close\r\n\r\n');
				if (upgrade) this.upgrades += 1;
				const far = net.connect(this.target, '127.0.0.1');
				for (const [socket, other] of [[near, far], [far, near]]) {
					const line = { socket, upgrade };
					this.lines.add(line);
					socket.on('error', () => {}).on('close', () => { this.lines.delete(line); other.destroy(); });
				}
				far.write(head);
				near.pipe(far);
				far.pipe(near);
			});
		}).on('tlsClientError', () => {}).listen(0, '127.0.0.1');
		await new Promise((done) => this.server.once('listening', done));
		this.port = this.server.address().port;
		this.url = `https://localhost:${this.port}`;
		return this;
	}
	cut() { this.up = false; for (const { socket } of this.lines) socket.destroy(); }
	mend() { this.up = true; }
	allow_sockets(yes) { this.sockets = yes; if (!yes) for (const { socket, upgrade } of this.lines) if (upgrade) socket.destroy(); }
	close() { this.cut(); this.server.close(); }
}

// そのプロセスが開いている TCP の待受
export function listening(pid) {
	const mine = new Set(readdirSync(`/proc/${pid}/fd`).map((fd) => { try { return /^socket:\[(\d+)\]$/.exec(readlinkSync(`/proc/${pid}/fd/${fd}`))?.[1]; } catch { return undefined; } }));
	return ['tcp', 'tcp6'].filter((name) => existsSync(`/proc/net/${name}`)).flatMap((name) => readFileSync(`/proc/net/${name}`, 'utf8').split('\n').slice(1).map((line) => line.trim().split(/\s+/)))
		.filter((row) => row[3] === '0A' && mine.has(row[9])).map((row) => row[1]);
}
