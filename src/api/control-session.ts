/**
 * /v1/control — 管制セッションの API (loopback 認可の内側)。
 *
 * - GET  /v1/control/status        設定・保持者・管制セッションの生死
 * - GET  /v1/control/board         進捗ボード全件
 * - GET  /v1/control/sessions      ボードの行 + プランと進捗 (Cc v5 実装メモ 13)
 * - GET  /v1/control/merge-playtest-returns  マージ後の帰還受付履歴
 * - POST /v1/control/instructions  管制セッションからの追加指示
 *
 * @implements spec/feature/control-session.md — API / 6. ON / OFF / CC-CTL-INV-06
 */
import { Hono } from "hono";
import { z } from "zod";
import type { ControlBoardRowWithLink } from "../control-session/session-link.js";
import type { ControlHolder } from "../control-session/holder-store.js";
import type { DispatchResult, InstructionOrigin } from "../control-session/instruction-dispatch.js";
import type { ExternalBridgeReader } from "../control-session/external-bridge-status.js";
import type { MergeReturnView } from "../conflux/merge-return-progress.js";
import type { SessionWithProgress } from "../control-session/session-progress-view.js";
import type { Awaitable } from "../shared/awaitable.js";

const InstructionSchema = z.object({
  from_session_id: z.string().min(1),
  targets: z.array(z.string().min(1)).min(1).max(50),
  text: z.string().trim().min(1).max(4000),
});

export interface ControlSessionApiDeps {
  isEnabled(): boolean;
  holder(): ControlHolder | null;
  currentControlSessionId(): Awaitable<string | null>;
  boardRows(): Promise<ControlBoardRowWithLink[]>;
  externalBridges?: ExternalBridgeReader;
  mergeReturns?: () => Promise<MergeReturnView[]>;
  /** ボードの行 + プランと進捗 (Cc v5 実装メモ 13)。無ければ /sessions は 404。 */
  sessionProgress?: () => Promise<SessionWithProgress[]>;
  dispatch(input: { targets: string[]; text: string; origin: InstructionOrigin }): Promise<DispatchResult>;
}

export function controlSessionRouter(deps: ControlSessionApiDeps): Hono {
  const app = new Hono();

  app.get("/status", async (c) => {
    const holder = deps.holder();
    return c.json({
      enabled: deps.isEnabled(),
      generation: holder?.generation ?? null,
      spawned_at: holder?.spawned_at ?? null,
      control_session_id: deps.isEnabled() ? await deps.currentControlSessionId() : null,
    });
  });

  app.get("/board", async (c) => {
    if (!deps.isEnabled()) return c.json({ error: "control_disabled" }, 409);
    return c.json({ items: await deps.boardRows(), external_bridges: await deps.externalBridges?.() ?? [] });
  });

  app.get("/sessions", async (c) => {
    if (!deps.isEnabled()) return c.json({ error: "control_disabled" }, 409);
    if (!deps.sessionProgress) return c.json({ error: "not_found" }, 404);
    c.header("cache-control", "no-store");
    return c.json({ items: await deps.sessionProgress() });
  });

  app.get("/merge-playtest-returns", async (c) => c.json({ items: await deps.mergeReturns?.() ?? [] }));

  app.post("/instructions", async (c) => {
    if (!deps.isEnabled()) return c.json({ error: "control_disabled" }, 409);
    const parsed = InstructionSchema.safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ error: "invalid_request", detail: parsed.error.issues.map((i) => i.message) }, 400);
    const controlId = await deps.currentControlSessionId();
    const holder = deps.holder();
    // 追加指示は現在の管制セッションからだけ受け付ける (CC-CTL-INV-06)。
    if (!controlId || !holder || parsed.data.from_session_id !== controlId) {
      return c.json({ error: "not_control_session" }, 403);
    }
    const result = await deps.dispatch({
      targets: parsed.data.targets.filter((id) => id !== controlId),
      text: parsed.data.text,
      origin: { kind: "control", generation: holder.generation },
    });
    return c.json(result);
  });

  return app;
}
