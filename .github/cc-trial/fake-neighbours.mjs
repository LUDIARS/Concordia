// 試しの間だけ、隣の2つの口をまねる (GitHub の runner だけで使う)。8086 = Cernere の自動接続の場所、20241 = cloudflared の道の一覧
import http from 'node:http';
import { readFileSync } from 'node:fs';
const say = (port, body) => http.createServer((_, out) => { out.setHeader('content-type', 'application/json'); out.end(body()); }).listen(port, '127.0.0.1');
say(8086, () => '{"connectUrl":"https://cr.ai-run-do.com/connect"}');
say(20241, () => readFileSync(process.argv[2], 'utf8'));
