import { describe, expect, it } from "vitest";
import { decideChildReport, readLastReportedKey, reportKeyOf, reportMetadata, REPO_AGENT_REPORT_METADATA_KEY } from "./repo-agent-report.js";

const base = {
  childActive: true, parentActive: true, idle: true, awaitingHuman: false,
  lastFrame: { ts: 10, text: "終わりました" }, lastReportedKey: null,
};

describe("decideChildReport", () => {
  it("待機中なら idle、 判断待ちなら awaiting_human を優先して報告する", () => {
    expect(decideChildReport(base)).toMatchObject({ action: "report", kind: "idle", text: "終わりました" });
    expect(decideChildReport({ ...base, awaitingHuman: true })).toMatchObject({ action: "report", kind: "awaiting_human" });
    expect(decideChildReport({ ...base, idle: false, awaitingHuman: true })).toMatchObject({ action: "report", kind: "awaiting_human" });
  });

  it("作業中・子が非 active・親が非 active・発言なし・報告済みは見送る", () => {
    expect(decideChildReport({ ...base, idle: false })).toEqual({ action: "skip", reason: "working" });
    expect(decideChildReport({ ...base, childActive: false })).toEqual({ action: "skip", reason: "child_inactive" });
    expect(decideChildReport({ ...base, parentActive: false })).toEqual({ action: "skip", reason: "parent_inactive" });
    expect(decideChildReport({ ...base, lastFrame: { ts: 10, text: "  " } })).toEqual({ action: "skip", reason: "no_message" });
    expect(decideChildReport({ ...base, lastReportedKey: reportKeyOf(base.lastFrame) })).toEqual({ action: "skip", reason: "already_reported" });
  });

  it("鍵は時刻と本文で変わり、 metadata から読み戻せる", () => {
    const key = reportKeyOf({ ts: 10, text: "a" });
    expect(key).not.toBe(reportKeyOf({ ts: 10, text: "b" }));
    expect(key).not.toBe(reportKeyOf({ ts: 11, text: "a" }));
    expect(readLastReportedKey({ [REPO_AGENT_REPORT_METADATA_KEY]: reportMetadata(key, "idle", 1) })).toBe(key);
    expect(readLastReportedKey({ [REPO_AGENT_REPORT_METADATA_KEY]: "broken" })).toBeNull();
    expect(readLastReportedKey({})).toBeNull();
  });
});
