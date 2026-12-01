import { describe, expect, it } from "vitest";
import {
  buildLictorInjectNoticeText,
  claimLictorInjectNotice,
  isLictorInjectNoticeKind,
  LICTOR_INJECT_DROPPED_KIND,
  LICTOR_INJECT_HELD_STARTUP_KIND,
  LICTOR_INJECT_NOTICE_METADATA_KEY,
  LICTOR_INJECT_NOTICE_WINDOW_SEC,
  LICTOR_INJECT_UNSUBMITTED_KIND,
} from "./lictor-inject-notice.js";

describe("lictor-inject-notice", () => {
  it("対象の kind だけを通知対象にする", () => {
    expect(isLictorInjectNoticeKind(LICTOR_INJECT_UNSUBMITTED_KIND)).toBe(true);
    expect(isLictorInjectNoticeKind(LICTOR_INJECT_HELD_STARTUP_KIND)).toBe(true);
    expect(isLictorInjectNoticeKind("prompt")).toBe(false);
  });

  it("不達の通知は数値と source だけを載せ、 本文を含めない", () => {
    const text = buildLictorInjectNoticeText(LICTOR_INJECT_UNSUBMITTED_KIND, {
      source: "auto:repo-agent", chars: 123, forced_enter_count: 5, waited_ms: 12000, provider: "claude", text: "秘密の依頼文",
    });
    expect(text).toContain("123 文字");
    expect(text).toContain("source auto:repo-agent");
    expect(text).toContain("Enter 再送 5 回");
    expect(text).toContain("12 秒待機");
    expect(text).not.toContain("秘密の依頼文");
  });

  it("任意文字列の source・確認画面名は載せない", () => {
    const text = buildLictorInjectNoticeText(LICTOR_INJECT_UNSUBMITTED_KIND, { source: "neco @everyone 本文" });
    expect(text).not.toContain("@everyone");
    const held = buildLictorInjectNoticeText(LICTOR_INJECT_HELD_STARTUP_KIND, { held_count: 2, startup_dialog: "<script>" });
    expect(held).not.toContain("<script>");
    expect(held).toContain("2 件");
  });

  it("破棄の通知は場所と理由を載せ、 本文を含めない", () => {
    expect(isLictorInjectNoticeKind(LICTOR_INJECT_DROPPED_KIND)).toBe(true);
    const text = buildLictorInjectNoticeText(LICTOR_INJECT_DROPPED_KIND, {
      stage: "pre_attach", reason: "hold_expired", source: "cc-session-work-policy", chars: 40, text: "秘密の依頼文",
    });
    expect(text).toContain("破棄しました");
    expect(text).toContain("stage pre_attach");
    expect(text).toContain("reason hold_expired");
    expect(text).toContain("40 文字");
    expect(text).not.toContain("秘密の依頼文");
  });

  it("起動保留は件数・経過・確認画面の種別を載せる", () => {
    const text = buildLictorInjectNoticeText(LICTOR_INJECT_HELD_STARTUP_KIND, { held_count: 1, waited_ms: 30000, startup_dialog: "mcp-server-approval" });
    expect(text).toContain("1 件");
    expect(text).toContain("30 秒経過");
    expect(text).toContain("mcp-server-approval");
  });

  it("同じ種類は抑止期間内に 1 回だけ、 別の種類・期間後は通す", () => {
    const first = claimLictorInjectNotice({ other: 1 }, LICTOR_INJECT_UNSUBMITTED_KIND, 1000);
    expect(first).toMatchObject({ other: 1, [LICTOR_INJECT_NOTICE_METADATA_KEY]: { [LICTOR_INJECT_UNSUBMITTED_KIND]: 1000 } });
    expect(claimLictorInjectNotice(first!, LICTOR_INJECT_UNSUBMITTED_KIND, 1000 + LICTOR_INJECT_NOTICE_WINDOW_SEC - 1)).toBeNull();
    expect(claimLictorInjectNotice(first!, LICTOR_INJECT_HELD_STARTUP_KIND, 1001)).not.toBeNull();
    expect(claimLictorInjectNotice(first!, LICTOR_INJECT_UNSUBMITTED_KIND, 1000 + LICTOR_INJECT_NOTICE_WINDOW_SEC)).not.toBeNull();
  });

  it("壊れた記録は無いものとして扱う", () => {
    expect(claimLictorInjectNotice({ [LICTOR_INJECT_NOTICE_METADATA_KEY]: "x" }, LICTOR_INJECT_UNSUBMITTED_KIND, 5)).not.toBeNull();
  });
});
