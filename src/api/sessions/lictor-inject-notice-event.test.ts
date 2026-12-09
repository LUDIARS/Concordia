import { describe, expect, it } from "vitest";
import { applyLictorInjectNoticeEvent, LICTOR_INJECT_NOTICE_AUTHOR, type LictorInjectNoticeDeps } from "./lictor-inject-notice-event.js";

function harness() {
  let metadata: Record<string, unknown> = {};
  const inserted: Array<Record<string, unknown>> = [];
  const announced: unknown[] = [];
  const deps: LictorInjectNoticeDeps = {
    repo: { updateMetadata: async (_id, update) => { metadata = update(metadata); } },
    chat: { insert: ((input: Record<string, unknown>) => { inserted.push(input); return { id: inserted.length, ...input }; }) as never },
    announce: (message) => { announced.push(message); },
  };
  return { deps, inserted, announced, metadata: () => metadata };
}

describe("applyLictorInjectNoticeEvent", () => {
  it("不達の event をセッションの system 投稿として 1 回だけ知らせ、 連投を抑える", async () => {
    const h = harness();
    expect(await applyLictorInjectNoticeEvent(h.deps, "s1", "lictor.inject.unsubmitted", { chars: 10 }, 100)).toBe(true);
    expect(await applyLictorInjectNoticeEvent(h.deps, "s1", "lictor.inject.unsubmitted", { chars: 11 }, 160)).toBe(false);
    expect(h.inserted).toHaveLength(1);
    expect(h.inserted[0]).toMatchObject({ channel: "system", session_id: "s1", author_label: LICTOR_INJECT_NOTICE_AUTHOR, is_actionable: false });
    expect(h.announced).toHaveLength(1);
  });

  it("起動保留は別の種類として知らせ、 対象外の kind は何もしない", async () => {
    const h = harness();
    await applyLictorInjectNoticeEvent(h.deps, "s1", "lictor.inject.unsubmitted", {}, 100);
    expect(await applyLictorInjectNoticeEvent(h.deps, "s1", "lictor.inject.held_startup", { held_count: 1 }, 101)).toBe(true);
    expect(await applyLictorInjectNoticeEvent(h.deps, "s1", "prompt", {}, 102)).toBe(false);
    expect(h.inserted).toHaveLength(2);
  });
});
