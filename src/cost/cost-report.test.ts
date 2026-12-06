import { describe, it, expect } from "vitest";
import type { SessionsRepo } from "../db/sessions-repo.js";
import * as costReport from "./cost-report.js";
import { collectCostReport } from "./cost-report.js";

describe("collectCostReport", () => {
  // 2026-12-06 C1: 資格情報ファイルを読んで Claude の使用量を取る経路は撤去した。
  it("Claude の利用枠は取得せず null で返す (資格情報を読まない)", async () => {
    const sessionsRepo = { listSessions: () => [] } as unknown as SessionsRepo;
    const report = await collectCostReport(sessionsRepo, {
      codexRateFetcher: async () => null,
      agyUsageFetcher: async () => null,
      grokUsageReader: async () => null,
    });
    expect(report.claudeUsage).toBeNull();
  });
});

// 2026-12-06 (neco 決定): 残量・費用は Discord/Slack に投稿せず WebUI で見る。 チャンネル向けの描画は持たない。
describe("cost report rendering for chat", () => {
  it("is no longer provided", () => {
    expect("renderCostReportMarkdown" in costReport).toBe(false);
  });
});
