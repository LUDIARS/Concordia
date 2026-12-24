/**
 * ナレッジフローの委託 run を閉じる (spec/feature/slack-knowledge-flow.md KF-8)。
 *
 * ナレッジフローの委託は依頼・入力・保存先・保存形式だけを渡し、 Cc への完了報告を求めない
 * (knowledge-article-templates.ts)。 そのため委託先 (grok など) は結果を保存した後も入力待ちで残り、
 * run が running のまま委託の実行枠を塞ぐ。
 * 結果を受け入れるかはワーカーが判断するので、 受け入れた段階の request_key をワーカーがここへ送り、
 * Cc が run を completed で閉じて子セッションのプロセスを止める。 run の状態の正本は Cc のまま。
 * 失敗として数えた試行の run も同じ口で failed として閉じる。 次の試行は別のキーで起動するので、
 * 閉じないと前の試行の委託先が実行枠を塞ぎ続ける。
 * 時間切れは実行枠を待った時間を数えないよう、 子セッションの開始時刻から測る (GET /runs/started)。
 *
 * Tendentia の Grok 委託 (tendentia-grok-delegation.md) も同じ口を使う。 画面も子セッションも無いので、
 * 開始時刻は起こした側の控えから返し、 閉じると起こした側が自分の Grok を止める。 呼べるのは Tendentia だけ。
 */

import { Hono, type Context } from "hono";
import { z } from "zod";
import type { DelegationRunRow } from "../db/delegation-repo.js";
import { isBriefOnlyCallName } from "../delegation/brief-only.js";
import { isTendentiaGrokCallName } from "../personal-contract/tendentia-grok.js";
import { TENDENTIA_CALLER_TOKEN_HEADER, tendentiaCallerVerified } from "../shared/tendentia-caller-token.js";
import { requestKeyRunId } from "../delegation/request-key.js";
import { emitDelegationRunChanged } from "../delegation/run-events.js";
import type { CompletedSessionStopResult } from "../control/session-end-process.js";
import type { Awaitable } from "../shared/awaitable.js";

/** まだ終わっていない run の状態。 queued も閉じる (結果が揃った・捨てた試行を後から起動しない)。 */
const OPEN_STATUSES: ReadonlySet<string> = new Set(["queued", "launching", "spawned", "running"]);

/** 捨てた試行として failed で閉じた run に残す理由。 */
export const KNOWLEDGE_STAGE_ABANDONED_ERROR = "knowledge_flow_stage_abandoned";

export type KnowledgeRunOutcome = "completed" | "failed";

export interface KnowledgeFlowRunDeps {
  findRun(id: string): Promise<DelegationRunRow | null>;
  closeRun(id: string, outcome: KnowledgeRunOutcome): Promise<DelegationRunRow | null>;
  /** 子セッションの metadata (Lictor / agent-client の PID を持つ)。 セッションが無ければ undefined。 */
  childMetadata(sessionId: string): Awaitable<string | null | undefined>;
  /** 子セッションの開始時刻 (epoch ミリ秒)。 セッションが無ければ null。 */
  childStartedAt(sessionId: string): Awaitable<number | null>;
  stopProcesses(metadata: string | null): Promise<CompletedSessionStopResult>;
  emitChanged?: (run: DelegationRunRow) => void;
  /** Tendentia 呼び出し元トークン。 未設定なら Tendentia の run には触らせない (fail-closed)。 */
  tendentiaCallerToken?: string | null;
  /** 子セッションの無い委託を起こした時刻 (epoch ミリ秒)。 */
  headlessStartedAt?(run: DelegationRunRow): Awaitable<number | null>;
}

const RequestKey = z.string().trim().min(1).max(512);
const Close = z.object({ request_key: RequestKey, outcome: z.enum(["completed", "failed"]).default("completed") }).strict();

export function knowledgeFlowRunsRouter(deps: KnowledgeFlowRunDeps): Hono {
  const app = new Hono();
  /** この口で扱ってよい run か。 だめなら理由を返す。 */
  const refusal = (c: Context, run: DelegationRunRow): string | null => {
    if (!isBriefOnlyCallName(run.call_name)) return "scope_mismatch";
    return isTendentiaGrokCallName(run.call_name)
      && !tendentiaCallerVerified(c.req.header(TENDENTIA_CALLER_TOKEN_HEADER), deps.tendentiaCallerToken)
      ? "tendentia_caller_required" : null;
  };
  /** 委託先が動き始めた時刻。 待ち行列にいる間・子が無い run・知らないキーは null。 */
  app.get("/runs/started", async (c) => {
    const key = RequestKey.safeParse(c.req.query("request_key"));
    if (!key.success) return c.json({ error: "invalid_request_key" }, 400);
    const run = await deps.findRun(requestKeyRunId(key.data));
    const refused = run && refusal(c, run);
    if (refused) return c.json({ error: refused }, 403);
    if (run && isTendentiaGrokCallName(run.call_name)) {
      return c.json({ started_at: run.status === "queued" ? null : await deps.headlessStartedAt?.(run) ?? null });
    }
    return c.json({ started_at: run?.child_session_id ? await deps.childStartedAt(run.child_session_id) : null });
  });
  /** 受け入れた段階 (completed)・捨てた試行 (failed) の run を閉じる。 同じキーを何度送っても結果は変わらない。 */
  app.post("/runs/complete", async (c) => {
    const input = Close.safeParse(await c.req.json().catch(() => null));
    if (!input.success) return c.json({ error: "invalid_request_key" }, 400);
    const run = await deps.findRun(requestKeyRunId(input.data.request_key));
    if (!run) return c.json({ ok: true, closed: false, reason: "not_found" });
    const refused = refusal(c, run);
    if (refused) return c.json({ error: refused }, 403);
    if (!OPEN_STATUSES.has(run.status)) return c.json({ ok: true, closed: false, reason: "not_active", status: run.status });
    const closed = await deps.closeRun(run.id, input.data.outcome);
    if (closed) (deps.emitChanged ?? emitDelegationRunChanged)(closed);
    const metadata = run.child_session_id ? await deps.childMetadata(run.child_session_id) : undefined;
    const stop = metadata === undefined ? null : await deps.stopProcesses(metadata);
    return c.json({ ok: true, closed: true, status: closed?.status ?? null,
      stopped: stop?.stopped ?? [], stop_failed: stop?.failed ?? [] });
  });
  return app;
}
