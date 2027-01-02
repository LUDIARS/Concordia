/**
 * `/v1/instructions` — 外部エージェント (dots / Duet / Muse / Grok / Gemini) 向けの HTTP ポーリング指令ブリッジ
 * (spec/feature/agent-instructions-bridge.md)。
 *
 *   POST /v1/instructions               登録 (loopback のみ。公開経由は 403)
 *   GET  /v1/instructions               ポーリング (公開経由は専用の鍵 x-excubitor-token か Authorization が要る)
 *   POST /v1/instructions/desk-requests 出し手の依頼を起動の提案 (agent-request / pending) として受付 (同上。起動しない)
 *   POST /v1/instructions/:id/ack       受領確認 (同上)
 *   POST /v1/instructions/:id/result    結果報告 (同上)
 *   GET  /v1/instructions/history       一覧 (loopback のみ。新しい順、 agent / status で絞る。 Web の「Muse 指令」。 中継の状態があれば relay を添える)
 *   GET  /v1/instructions/:id           状態確認 (loopback のみ)
 *
 * 公開ホストの SSO と応答キャッシュより前に登録する (buildApp)。 ここで返した応答は後続へ進まない。
 * 公開経由の鍵は本文を読む前に確かめる (欠落・不一致・鍵の未設定は 401)。 鍵は全宛先・出し手 (dots / duet / muse / grok / gemini) で共用し、 宛先は `agent` で名乗る。 エラーは `{ error: { code, message } }`。
 *
 * @implements spec/feature/agent-instructions-bridge.md — 受け口
 */

import type { Awaitable } from "../shared/awaitable.js";
import { Hono, type Context, type MiddlewareHandler } from "hono";
import { bodyLimit } from "hono/body-limit";
import type { InstructionAccessGate } from "../agent-instructions/public-access.js";
import { INSTRUCTION_ID_PATTERN } from "../agent-instructions/instruction-policy.js";
import { parseAck, parseHistoryQuery, parsePollQuery, parseRegister, parseResult, type RequestError } from "../agent-instructions/instruction-requests.js";
import type { InstructionService } from "../agent-instructions/instruction-service.js";
import type { createDeskAgentIntake } from "./desk-agent-intake.js";

export const AGENT_INSTRUCTIONS_PATH = "/v1/instructions";
/** 本文の上限。 params 8000 / detail 16000 バイトに JSON の余白を足す。 */
export const AGENT_INSTRUCTIONS_MAX_BODY_BYTES = 64 * 1024;

export interface AgentInstructionsDeps {
  service: InstructionService;
  deskIntake?: ReturnType<typeof createDeskAgentIntake>;
  access: InstructionAccessGate;
  /** 一覧の行に添える後追いの状態 (Muse の試遊結果の中継)。 無ければ添えない。 */
  annotate?: (id: string) => Awaitable<Record<string, unknown> | null>;
  log?: { info: (detail: Record<string, unknown>, message: string) => void; warn: (detail: Record<string, unknown>, message: string) => void };
}

type Status = 400 | 401 | 403 | 404 | 409 | 413 | 500;

function fail(c: Context, status: Status, error: RequestError): Response {
  c.header("cache-control", "no-store");
  return c.json({ error }, status);
}

async function readJson(c: Context): Promise<{ ok: true; body: unknown } | { ok: false }> {
  if (!(c.req.header("content-type") ?? "").toLowerCase().includes("application/json")) return { ok: false };
  try { return { ok: true, body: await c.req.json() }; } catch { return { ok: false }; }
}

const NOT_JSON: RequestError = { code: "invalid_body", message: "本文は Content-Type: application/json の JSON オブジェクトで送ってください" };
const NOT_FOUND: RequestError = { code: "not_found", message: "その指令はありません。 id と agent を確かめてください" };
const LOCAL_ONLY: RequestError = { code: "local_only", message: "この操作は Concordia の自宅側 (loopback) からだけ使えます" };
const TOKEN_REQUIRED: RequestError = { code: "token_required", message: "公開経由はヘッダー x-excubitor-token (または Authorization) に指令ブリッジ専用の鍵を付けて呼んでください。 鍵が違うときは Concordia の設定で入れ直した値を使ってください" };

export function agentInstructionsRouter(deps: AgentInstructionsDeps): Hono {
  const app = new Hono();
  const header = (c: Context) => (name: string) => c.req.header(name);

  /** 公開経由なら専用の鍵を要求する (本文より前)。 loopback はそのまま通す。 */
  const guard: MiddlewareHandler = async (c, next) => {
    c.header("cache-control", "no-store");
    if (deps.access.origin(header(c)) === "public") {
      const decision = deps.access.authorizePublic(header(c));
      if (!decision.allowed) {
        // 鍵の値は出さない。 理由 (unset / unreadable / missing / mismatch / bound_required) だけ残す。
        deps.log?.warn({ method: c.req.method, path: c.req.path, reason: decision.reason }, "agent-instructions public request rejected by intake key");
        return fail(c, 401, TOKEN_REQUIRED);
      }
      // 宛先別鍵の束縛先 (CC-INST-INV-13)。共用鍵・loopback は null で、名乗りチェックをしない。
      c.set("instructionBoundAgent" as never, decision.boundAgent as never);
    }
    await next();
  };
  /** 宛先別鍵で入った要求が、束縛先と違う agent を名乗っていないか。違えば 403。 */
  const boundRefusal = (c: Context, claimedAgent: string | undefined): Response | null => {
    const bound = c.get("instructionBoundAgent" as never) as string | null | undefined;
    if (!bound || claimedAgent === bound) return null;
    deps.log?.warn({ method: c.req.method, path: c.req.path, boundAgent: bound, claimedAgent: claimedAgent ?? null },
      "agent-instructions public request claimed an agent outside its bound key");
    return fail(c, 403, { code: "agent_bound_key_mismatch", message: "この鍵は別の宛先専用です。宛先ごとの鍵を使ってください" });
  };
  /** 公開経由を鍵に関係なく拒否する (登録・状態確認)。 */
  const localOnly: MiddlewareHandler = async (c, next) => {
    c.header("cache-control", "no-store");
    if (deps.access.origin(header(c)) === "public") return fail(c, 403, LOCAL_ONLY);
    await next();
  };
  const limit = bodyLimit({
    maxSize: AGENT_INSTRUCTIONS_MAX_BODY_BYTES,
    onError: (c) => fail(c, 413, { code: "too_large", message: `本文は ${AGENT_INSTRUCTIONS_MAX_BODY_BYTES} バイト以内にしてください` }),
  });
  const validId = (c: Context): string | null => {
    const id = c.req.param("id") ?? "";
    return INSTRUCTION_ID_PATTERN.test(id) ? id : null;
  };

  app.post("/", localOnly, limit, async (c) => {
    const read = await readJson(c);
    if (!read.ok) return fail(c, 400, NOT_JSON);
    const parsed = parseRegister(read.body);
    if (!parsed.ok) return fail(c, 400, parsed.error);
    // 冪等キー (CC-INST-INV-14)。応答喪失時の再送で指令を増やさない。
    const idempotencyKey = c.req.header("idempotency-key")?.trim();
    if (idempotencyKey !== undefined && idempotencyKey !== "") {
      if (idempotencyKey.length > 200 || /[\u0000-\u001F\u007F]/.test(idempotencyKey)) {
        return fail(c, 400, { code: "invalid_idempotency_key", message: "Idempotency-Key は制御文字なし 200 文字以内にしてください" });
      }
      const outcome = await deps.service.registerIdempotent(parsed.value, idempotencyKey);
      if (outcome.kind === "conflict") {
        return fail(c, 409, { code: "idempotency_conflict", message: "同じ Idempotency-Key で内容の違う指令が既に登録されています。キーを変えるか、既存の指令を確かめてください" });
      }
      const duplicate = outcome.kind === "duplicate";
      if (!duplicate) deps.log?.info({ id: outcome.result.id, agent: parsed.value.agent, type: parsed.value.type }, "agent instruction registered");
      return c.json({ duplicate, data: { instruction: outcome.result } }, duplicate ? 200 : 201);
    }
    const instruction = await deps.service.register(parsed.value);
    deps.log?.info({ id: instruction.id, agent: parsed.value.agent, type: parsed.value.type }, "agent instruction registered");
    return c.json({ data: { instruction } }, 201);
  });

  app.get("/", guard, async (c) => {
    const parsed = parsePollQuery((name) => c.req.query(name));
    if (!parsed.ok) return fail(c, 400, parsed.error);
    const refused = boundRefusal(c, parsed.value.agent);
    if (refused) return refused;
    const instructions = await deps.service.poll(parsed.value.agent, parsed.value.status, parsed.value.limit);
    return c.json({ data: { instructions } }, 200);
  });

  app.post("/desk-requests", guard, limit, async (c) => {
    if (!deps.deskIntake) return fail(c, 404, NOT_FOUND);
    const read = await readJson(c);
    if (!read.ok) return fail(c, 400, NOT_JSON);
    const claimed = read.body && typeof read.body === "object"
      ? ((read.body as Record<string, unknown>).issuer ?? (read.body as Record<string, unknown>).agent ?? "dots")
      : undefined;
    const refused = boundRefusal(c, typeof claimed === "string" ? claimed : undefined);
    if (refused) return refused;
    const outcome = await deps.deskIntake(read.body, deps.access.origin(header(c)) === "public");
    return c.json(outcome.body, outcome.status);
  });

  app.post("/:id/ack", guard, limit, async (c) => {
    const id = validId(c);
    if (!id) return fail(c, 404, NOT_FOUND);
    const read = await readJson(c);
    if (!read.ok) return fail(c, 400, NOT_JSON);
    const parsed = parseAck(read.body);
    if (!parsed.ok) return fail(c, 400, parsed.error);
    const refused = boundRefusal(c, parsed.value.agent) ?? boundRefusal(c, id.split(":")[1]);
    if (refused) return refused;
    const outcome = await deps.service.ack(id, parsed.value.agent);
    if (outcome.kind === "not_found") return fail(c, 404, NOT_FOUND);
    if (outcome.kind === "conflict") {
      return fail(c, 409, { code: "already_finished", message: `この指令は ${outcome.status} で終わっています。 ack は送り直さず次の指令へ進んでください` });
    }
    const duplicate = outcome.kind === "duplicate";
    if (!duplicate) deps.log?.info({ id }, "agent instruction acked");
    return c.json({ duplicate, data: { instruction: { id, status: outcome.status, ackedAt: outcome.ackedAt } } }, duplicate ? 200 : 202);
  });

  app.post("/:id/result", guard, limit, async (c) => {
    const id = validId(c);
    if (!id) return fail(c, 404, NOT_FOUND);
    const read = await readJson(c);
    if (!read.ok) return fail(c, 400, NOT_JSON);
    const parsed = parseResult(read.body);
    if (!parsed.ok) return fail(c, 400, parsed.error);
    const refused = boundRefusal(c, parsed.value.agent) ?? boundRefusal(c, id.split(":")[1]);
    if (refused) return refused;
    const outcome = await deps.service.recordResult(id, parsed.value);
    if (outcome.kind === "not_found") return fail(c, 404, NOT_FOUND);
    if (outcome.kind === "conflict") {
      return fail(c, 409, { code: "result_conflict", message: `この指令には別の結果 (${outcome.status}) が記録済みです。 同じ結果の再送だけが受け付けられます` });
    }
    const duplicate = outcome.kind === "duplicate";
    if (!duplicate) deps.log?.info({ id, status: outcome.status }, "agent instruction finished");
    return c.json({
      delivered: true,
      failed: false,
      duplicate,
      data: { instruction: { id, status: outcome.status, finishedAt: outcome.finishedAt } },
    }, duplicate ? 200 : 202);
  });

  // `/:id` より前に置く ("history" は指令 ID の形ではないが、 順序で取り違えを防ぐ)。
  app.get("/history", localOnly, async (c) => {
    const parsed = parseHistoryQuery((name) => c.req.query(name));
    if (!parsed.ok) return fail(c, 400, parsed.error);
    const instructions = [];
    for (const record of await deps.service.history(parsed.value)) {
      const relay = (await deps.annotate?.(record.id)) ?? null;
      instructions.push(relay ? { ...record, relay } : record);
    }
    return c.json({ data: { instructions } }, 200);
  });

  app.get("/:id", localOnly, async (c) => {
    const id = validId(c);
    const instruction = id ? await deps.service.get(id) : null;
    if (!instruction) return fail(c, 404, NOT_FOUND);
    return c.json({ data: { instruction } }, 200);
  });

  app.all("*", guard, (c) => fail(c, 404, { code: "not_found", message: "このパスはありません。 /v1/instructions の決められた口だけが使えます" }));
  app.onError((error, c) => {
    deps.log?.warn({ path: c.req.path, error: error instanceof Error ? error.message : String(error) }, "agent-instructions request failed");
    return fail(c, 500, { code: "internal_error", message: "処理できませんでした。 ack / result は同じ内容で再送できます (冪等)。 登録は GET で積まれていないか確かめてから送り直してください" });
  });
  return app;
}

/** buildApp から呼ぶ。 SSO と応答キャッシュより前に置くこと。 */
export function registerAgentInstructionsRoute(app: Hono, deps: AgentInstructionsDeps): void {
  app.route(AGENT_INSTRUCTIONS_PATH, agentInstructionsRouter(deps));
}
