import type { DbQueryable } from "../db/port/types.js";
import { reconcilePendingQuestionLifecycle } from "../db/pending-question-lifecycle.js";
import { eventBus } from "../events.js";
import { createChildLogger } from "../shared/logger.js";

/**
 * One owner for event subscription and deadline timer; restart reconciles existing rows.
 * 走っている間に来た起床は 1 回にまとめ、 終わった後にもう 1 度走らせる (取りこぼさず、 重ねない)。
 */
export function startQuestionLifecycleWatch(db: DbQueryable): { stop(): void; idle(): Promise<void> } {
  const log = createChildLogger("question-lifecycle");
  let running: Promise<void> | null = null;
  let again = false;
  const scan = (): void => {
    if (running) {
      again = true;
      return;
    }
    running = (async () => {
      do {
        again = false;
        try {
          await reconcilePendingQuestionLifecycle(db, Math.floor(Date.now() / 1000));
        } catch (error) {
          log.error({ error }, "pending question lifecycle reconciliation failed");
        }
      } while (again);
    })().finally(() => { running = null; });
  };
  scan();
  const unsubscribe = eventBus.subscribe(event => {
    if (["session.ended", "session.lost", "session.started", "question.posted"].includes(event.type)) scan();
  });
  const timer = setInterval(scan, 30_000);
  timer.unref();
  return {
    stop: () => { clearInterval(timer); unsubscribe(); },
    idle: async () => { while (running) await running; },
  };
}
