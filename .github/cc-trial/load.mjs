// 試しの Cc に読み取りの負荷をかける (GitHub の runner だけで使う)。1.6万回を8本で読む。1つでも届かない要求があれば 1 で終わる
import http from 'node:http';
const port = 11211;
const paths = ['/v1/health', '/v1/control/cards', '/v1/hub/services', '/v1/session-runs/ledger', '/', '/v1/monitor', '/v1/taskflow/overview', '/v1/prs'];
const total = Number(process.argv[2] ?? 16000);
const agent = new http.Agent({ keepAlive: true, maxSockets: 8 });
const codes = {};
let sent = 0;
const one = (path) => new Promise((done) => {
	const request = http.get({ host: '127.0.0.1', port, path, agent, timeout: 30000 }, (response) => {
		response.resume();
		response.on('end', () => done(response.statusCode));
		response.on('error', () => done('broken'));
	});
	request.on('timeout', () => request.destroy());
	request.on('error', () => done('error'));
});
const worker = async () => {
	while (sent < total) {
		const path = paths[sent % paths.length];
		sent += 1;
		const key = `${path} ${await one(path)}`;
		codes[key] = (codes[key] ?? 0) + 1;
	}
};
const began = Date.now();
await Promise.all(Array.from({ length: 8 }, worker));
console.log(JSON.stringify({ total, seconds: (Date.now() - began) / 1000, codes }, null, 1));
agent.destroy();
process.exitCode = Object.keys(codes).some((key) => /(error|broken)$/.test(key)) ? 1 : 0;
