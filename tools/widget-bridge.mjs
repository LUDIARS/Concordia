// 本人の iPhone ウィジェット向けブリッジ (Excubitor の catalog `concordia-widget-bridge`)。
// 待受は loopback だけ。外からは Tailscale Serve (tailnet 内だけ、Funnel なし) が転送し、Serve が付ける
// `Tailscale-User-Login` がこの PC の持ち主 (Tailscale の本人) と一致する要求にだけ答える。
// - GET /cc-ai-usage (週間残量)
// - GET /ludiars-dashboard (残量・Actio・Memoria)
// - GET /cc-entry (本人の入口の選択肢: プロジェクト・本人のセッション・司令塔)
// - POST /cc-task, POST /cc-instruction, POST /cc-session-input (端末の鍵 Bearer 必須、16 KiB 上限、JSON 検証)
// spec: spec/feature/cost-observability.md (SPEC-COST-WIDGET-BRIDGE)
import { execFile } from "node:child_process";
import { createServer } from "node:http";
import { pathToFileURL } from "node:url";
import { promisify } from "node:util";
import { createReaders, dashboard, usageSnapshot } from "./widget-bridge-data.mjs";

const EMAIL = /^[^@\s]+@[^@\s]+$/;
const LOOPBACK_URL = /^http:\/\/(127\.0\.0\.1|localhost)(:\d+)?$/;

export const WIDGET_CALLER_TOKEN_ENV = "CONCORDIA_WIDGET_CALLER_TOKEN";
export const WIDGET_CALLER_TOKEN_HEADER = "x-concordia-widget-caller";
export const OWNER_DEVICE_KEY_HEADER = "x-concordia-owner-device";
export const WIDGET_CALLER_TOKEN_MIN_LENGTH = 32;
export const MAX_POST_BODY_BYTES = 16 * 1024;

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
 * 起動時に CONCORDIA_WIDGET_CALLER_TOKEN を env から取り出して消す (子プロセスへ渡さない)。
 * 32 文字未満・空文字は未設定扱い (null)。
 */
export function takeWidgetCallerTokenFromEnv(env = process.env) {
  let token = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== WIDGET_CALLER_TOKEN_ENV) continue;
    const value = typeof env[key] === "string" ? env[key].trim() : "";
    if (value.length >= WIDGET_CALLER_TOKEN_MIN_LENGTH && token === null) token = value;
    delete env[key];
  }
  return token;
}

/**
 * Authorization: Bearer <端末の鍵> から鍵を取り出す。平文は保存もログもしない。
 */
export function extractBearerDeviceKey(header) {
  if (typeof header !== "string") return null;
  const match = /^Bearer\s+(\S+)$/i.exec(header.trim());
  return match && match[1] ? match[1] : null;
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

/**
 * Concordia 本人の入口 (`/v1/owner-entry/*`) への転送クライアント。
 * callerToken が無ければ 503 widget_entry_unconfigured を返し、端末の鍵は保存もログもしない。
 */
export function createOwnerEntryClient(env = process.env, callerToken = null, fetchImpl = fetch) {
  const rawUrl = env.CONCORDIA_URL?.trim() ?? "";
  const concordia = rawUrl.replace(/\/$/, "");
  if (!concordia || !LOOPBACK_URL.test(concordia)) {
    throw new Error("CONCORDIA_URL must be a loopback URL (Excubitor injects it from the catalog)");
  }
  const validToken = typeof callerToken === "string" && callerToken.trim().length >= WIDGET_CALLER_TOKEN_MIN_LENGTH
    ? callerToken.trim()
    : null;

  async function forward(method, subpath, body, deviceKey) {
    if (!validToken) {
      return { status: 503, body: { error: "widget_entry_unconfigured" } };
    }
    const headers = { [WIDGET_CALLER_TOKEN_HEADER]: validToken };
    const init = {
      method,
      headers,
      redirect: "error",
      signal: AbortSignal.timeout(method === "POST" ? 15_000 : 10_000),
    };
    if (method === "POST") {
      headers["content-type"] = "application/json; charset=utf-8";
      headers[OWNER_DEVICE_KEY_HEADER] = deviceKey;
      init.body = JSON.stringify(body);
    }
    try {
      const response = await fetchImpl(`${concordia}/v1/owner-entry/${subpath}`, init);
      const parsed = await response.json().catch(() => null);
      if (parsed === null || typeof parsed !== "object") {
        return { status: 503, body: { error: "unavailable" } };
      }
      return { status: response.status, body: parsed };
    } catch {
      return { status: 503, body: { error: "unavailable" } };
    }
  }

  return {
    getOptions: () => forward("GET", "options", null, null),
    postTask: (body, deviceKey) => forward("POST", "tasks", body, deviceKey),
    postInstruction: (body, deviceKey) => forward("POST", "instructions", body, deviceKey),
    postSessionInput: (body, deviceKey) => forward("POST", "session-inputs", body, deviceKey),
  };
}

async function readJsonObjectBody(req, maxBytes = MAX_POST_BODY_BYTES) {
  const chunks = [];
  let total = 0;
  for await (const chunk of req) {
    const buf = Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk);
    total += buf.length;
    if (total > maxBytes) {
      return { ok: false, status: 413, error: "payload_too_large" };
    }
    chunks.push(buf);
  }
  const raw = Buffer.concat(chunks).toString("utf8");
  let parsed;
  try {
    parsed = JSON.parse(raw);
  } catch {
    return { ok: false, status: 400, error: "invalid_json" };
  }
  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) {
    return { ok: false, status: 400, error: "invalid_json" };
  }
  return { ok: true, body: parsed };
}

const POST_ROUTES = Object.freeze({
  "/cc-task": "postTask",
  "/cc-instruction": "postInstruction",
  "/cc-session-input": "postSessionInput",
});

export function bridge(owner, readers, ownerEntry = null) {
  if (!EMAIL.test(owner)) throw new Error("owner login required");
  return createServer(async (req, res) => {
    const send = (status, body) => {
      res.writeHead(status, {
        "Content-Type": "application/json; charset=utf-8",
        "Cache-Control": "no-store",
        "X-Content-Type-Options": "nosniff",
      });
      res.end(JSON.stringify(body));
    };

    const pathname = (req.url ?? "").split("?")[0];
    const isReadRoute = req.method === "GET"
      && (pathname === "/cc-ai-usage" || pathname === "/ludiars-dashboard" || pathname === "/cc-entry");
    const postAction = req.method === "POST" ? POST_ROUTES[pathname] : undefined;

    if (!isReadRoute && !postAction) {
      return send(404, { error: "not_found" });
    }

    const login = req.headers["tailscale-user-login"];
    if (typeof login !== "string" || login.trim().toLowerCase() !== owner) {
      return send(403, { error: "forbidden" });
    }

    if (req.method === "GET") {
      if (pathname === "/cc-entry") {
        if (!ownerEntry) return send(503, { error: "widget_entry_unconfigured" });
        const upstream = await ownerEntry.getOptions();
        return send(upstream.status, upstream.body);
      }
      try {
        return send(200, pathname === "/cc-ai-usage" ? usageSnapshot(await readers.limits()) : await dashboard(readers));
      } catch {
        return send(503, { error: "unavailable" });
      }
    }

    // POST (/cc-task, /cc-instruction, /cc-session-input): 16 KiB 上限 → JSON 検証 → Bearer 端末鍵
    const bodyResult = await readJsonObjectBody(req, MAX_POST_BODY_BYTES);
    if (!bodyResult.ok) {
      return send(bodyResult.status, { error: bodyResult.error });
    }

    const deviceKey = extractBearerDeviceKey(req.headers.authorization);
    if (!deviceKey) {
      return send(403, { error: "owner_device_key_required" });
    }
    if (!ownerEntry) {
      return send(503, { error: "widget_entry_unconfigured" });
    }

    const upstream = await ownerEntry[postAction](bodyResult.body, deviceKey);
    return send(upstream.status, upstream.body);
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  adoptProcessCredentials(process.env);
  const widgetCallerToken = takeWidgetCallerTokenFromEnv(process.env);
  const port = Number(process.env.CONCORDIA_WIDGET_BRIDGE_PORT);
  if (!Number.isInteger(port) || port <= 0 || port > 65535) {
    throw new Error("CONCORDIA_WIDGET_BRIDGE_PORT is not set (Excubitor injects it from the catalog)");
  }
  const readers = createReaders();
  const ownerEntry = createOwnerEntryClient(process.env, widgetCallerToken);
  const owner = await resolveOwnerLogin();
  bridge(owner, readers, ownerEntry).listen(port, "127.0.0.1", () => {
    process.stdout.write(`widget bridge listening on loopback port ${port}\n`);
  });
}
