// 本人の iPhone ウィジェット向けブリッジ (Excubitor の catalog `concordia-widget-bridge`)。
// 待受は loopback だけ。外からは Tailscale Serve (tailnet 内だけ、Funnel なし) が転送し、Serve が付ける
// `Tailscale-User-Login` がこの PC の持ち主 (Tailscale の本人) と一致する GET だけに答える。
// 返すのは GET /cc-ai-usage (週間残量) と GET /ludiars-dashboard (残量・Actio・Memoria) の 2 つ。
// spec: spec/feature/cost-observability.md (SPEC-COST-WIDGET-BRIDGE)
import { execFile } from "node:child_process";
import { createServer } from "node:http";
import { pathToFileURL } from "node:url";
import { promisify } from "node:util";
import { createReaders, dashboard, usageSnapshot } from "./widget-bridge-data.mjs";

const EMAIL = /^[^@\s]+@[^@\s]+$/;

/**
 * DB・KVS の資格情報の名前 (src/db/process-credentials.ts の PROCESS_CREDENTIAL_ENV と同じ)。
 * このブリッジは配り先の表 (src/db/credential-distribution.ts) で DB も KVS も使わないので、届いても預からず捨てる。
 * TS の process-credentials.ts は tsx 無しで動く .mjs から読めないため、名前だけをここに置く。
 */
const PROCESS_CREDENTIAL_ENV = Object.freeze([
  "CONCORDIA_DATABASE_URL", "CONCORDIA_DATABASE_READONLY_URL", "CONCORDIA_KVS_URL", "CONCORDIA_KVS_HMAC_KEY",
]);

/**
 * 入口で資格情報を env から外す (子の `tailscale` へ渡さない)。Windows の env は大文字小文字を区別しないので区別せずに探す。
 * 外した名前を返す (値は返さない)。
 */
export function adoptProcessCredentials(env) {
  const removed = [];
  for (const key of Object.keys(env)) {
    const name = key.toUpperCase();
    if (!PROCESS_CREDENTIAL_ENV.includes(name)) continue;
    delete env[key];
    if (!removed.includes(name)) removed.push(name);
  }
  return removed;
}

/**
 * 受け付ける本人のログイン名。env CC_WIDGET_LOGIN があればそれ、無ければ `tailscale status --json` の
 * この PC の持ち主 (Self の UserID のログイン名)。どちらも無ければ起動しない (fail-fast)。
 */
export async function resolveOwnerLogin(env = process.env, runStatus = defaultTailscaleStatus) {
  const configured = env.CC_WIDGET_LOGIN?.trim().toLowerCase();
  if (configured) {
    if (!EMAIL.test(configured)) throw new Error("CC_WIDGET_LOGIN is not a login name");
    return configured;
  }
  const status = JSON.parse(await runStatus());
  const login = status?.User?.[String(status?.Self?.UserID)]?.LoginName;
  if (typeof login !== "string" || !EMAIL.test(login.trim())) {
    throw new Error("cannot resolve this PC's Tailscale owner (tailscale status --json)");
  }
  return login.trim().toLowerCase();
}

async function defaultTailscaleStatus() {
  const { stdout } = await promisify(execFile)("tailscale", ["status", "--json"], { windowsHide: true, timeout: 10_000 });
  return stdout;
}

export function bridge(owner, readers) {
  if (!EMAIL.test(owner)) throw new Error("owner login required");
  return createServer(async (req, res) => {
    const send = (status, body) => {
      res.writeHead(status, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff" });
      res.end(JSON.stringify(body));
    };
    const route = req.url === "/cc-ai-usage" ? "usage" : req.url === "/ludiars-dashboard" ? "dashboard" : null;
    if (req.method !== "GET" || !route) return send(404, { error: "not_found" });
    const login = req.headers["tailscale-user-login"];
    if (typeof login !== "string" || login.trim().toLowerCase() !== owner) return send(403, { error: "forbidden" });
    try {
      return send(200, route === "usage" ? usageSnapshot(await readers.limits()) : await dashboard(readers));
    } catch {
      return send(503, { error: "unavailable" });
    }
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  adoptProcessCredentials(process.env);
  const port = Number(process.env.CONCORDIA_WIDGET_BRIDGE_PORT);
  if (!Number.isInteger(port) || port <= 0 || port > 65535) {
    throw new Error("CONCORDIA_WIDGET_BRIDGE_PORT is not set (Excubitor injects it from the catalog)");
  }
  const readers = createReaders();
  const owner = await resolveOwnerLogin();
  bridge(owner, readers).listen(port, "127.0.0.1", () => {
    process.stdout.write(`widget bridge listening on loopback port ${port}\n`);
  });
}
