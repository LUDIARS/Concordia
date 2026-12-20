// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../../lib/admin-token.js";
import { LaunchProposalsPanel } from "./LaunchProposalsPanel.js";
import { groupPendingProposalsByKind } from "./MorningCheckSection.js";
import type { LaunchProposalView } from "./controlApi.js";

afterEach(() => {
  vi.unstubAllGlobals();
  storeAdminToken(null);
});

function makeProposal(patch: Partial<LaunchProposalView> & Pick<LaunchProposalView, "id" | "kind" | "title">): LaunchProposalView {
  return {
    source_key: `src-${patch.id}`,
    project: "Concordia",
    body: `${patch.title} の本文`,
    task_reference: null,
    preferred_target: "hq-pc",
    origin_ref: null,
    issuer: null,
    state: "pending",
    selected_stages: null,
    selected_commander: null,
    selected_target: null,
    run_note: null,
    ticket_id: null,
    launched_session_id: null,
    launch_error: null,
    dismiss_reason: null,
    created_at: 1_700_000_000_000,
    updated_at: 1_700_000_000_000,
    expires_at: 1_700_604_800_000,
    ...patch,
  };
}

describe("Web /control 朝の確認 (MorningCheckSection)", () => {
  it("groups only pending proposals in fixed kind order (owner-task / kaizen-fix / agent-request)", () => {
    const groups = groupPendingProposalsByKind([
      makeProposal({ id: "a1", kind: "agent-request", title: "出し手 1" }),
      makeProposal({ id: "k1", kind: "kaizen-fix", title: "カイゼン 1" }),
      makeProposal({ id: "o1", kind: "owner-task", title: "本人 1" }),
      makeProposal({ id: "k2", kind: "kaizen-fix", title: "見送り済み", state: "dismissed" }),
      makeProposal({ id: "a2", kind: "agent-request", title: "起動失敗", state: "launch_failed", launch_error: "err" }),
      makeProposal({ id: "o2", kind: "owner-task", title: "起動済み", state: "launched" }),
    ]);

    expect(groups.map((g) => g.kind)).toEqual(["owner-task", "kaizen-fix", "agent-request"]);
    expect(groups[0]!.proposals.map((p) => p.id)).toEqual(["o1"]);
    expect(groups[1]!.proposals.map((p) => p.id)).toEqual(["k1"]);
    expect(groups[2]!.proposals.map((p) => p.id)).toEqual(["a1"]);
  });

  it("受け入れ条件 4: /control の「朝の確認」欄に pending の提案が種類ごとに並び、実行・見送りできる", async () => {
    const runtimeToken = ["ui", "morning", "check", String(Date.now())].join("-");
    storeAdminToken(runtimeToken);

    const proposals: LaunchProposalView[] = [
      makeProposal({ id: "lp_agent", kind: "agent-request", title: "dots からの実装提案", issuer: "dots" }),
      makeProposal({ id: "lp_kaizen", kind: "kaizen-fix", title: "日次カイゼンの改善案", issuer: "kaizen" }),
      makeProposal({ id: "lp_owner", kind: "owner-task", title: "ウィジェット登録タスク", task_reference: "actio:101" }),
      makeProposal({ id: "lp_done", kind: "kaizen-fix", title: "すでに処理済み", state: "launched" }),
      makeProposal({ id: "lp_fail", kind: "agent-request", title: "再実行が必要な提案", state: "launch_failed", launch_error: "spawn error" }),
    ];

    const fetcher = vi.fn(async (url: unknown, init?: RequestInit) => {
      if (String(url) === "/v1/launch-proposals" && (!init?.method || init.method === "GET")) {
        return Response.json({ proposals, limit: 50, offset: 0 });
      }
      if (String(url) === "/v1/launch-proposals/lp_agent/dismiss" && init?.method === "POST") {
        const proposal = { ...proposals[0]!, state: "dismissed" as const };
        proposals[0] = proposal;
        return Response.json({ proposal });
      }
      return new Response("{}", { status: 404 });
    });
    vi.stubGlobal("fetch", fetcher);

    const container = document.createElement("div");
    document.body.append(container);
    const root = createRoot(container);

    try {
      await act(async () => {
        root.render(<LaunchProposalsPanel />);
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });

      const morningSection = container.querySelector<HTMLElement>('[aria-label="朝の確認"]');
      expect(morningSection).not.toBeNull();
      expect(morningSection!.textContent).toContain("朝の確認 (3)");

      // 3 種類が固定順 (owner-task -> kaizen-fix -> agent-request) で並ぶ
      const kindSections = [...morningSection!.querySelectorAll<HTMLElement>("[data-proposal-kind]")];
      expect(kindSections.map((el) => el.dataset.proposalKind)).toEqual([
        "owner-task",
        "kaizen-fix",
        "agent-request",
      ]);

      expect(kindSections[0]!.textContent).toContain("本人のタスク (1)");
      expect(kindSections[0]!.textContent).toContain("ウィジェット登録タスク");
      expect(kindSections[1]!.textContent).toContain("カイゼン (1)");
      expect(kindSections[1]!.textContent).toContain("日次カイゼンの改善案");
      expect(kindSections[2]!.textContent).toContain("出し手の依頼 (1)");
      expect(kindSections[2]!.textContent).toContain("dots からの実装提案");

      // 非 pending (launched / launch_failed) は「朝の確認」欄に入らない
      expect(morningSection!.textContent).not.toContain("すでに処理済み");
      expect(morningSection!.textContent).not.toContain("再実行が必要な提案");

      // 起動失敗は別セクションに表示される
      const failedSection = container.querySelector<HTMLElement>('[aria-label="起動失敗の提案"]');
      expect(failedSection?.textContent).toContain("再実行が必要な提案");

      // 朝の確認欄内のカードから「見送る」が動作する
      const dismissBtn = [...kindSections[2]!.querySelectorAll("button")].find((b) => b.textContent === "見送る")!;
      await act(async () => {
        dismissBtn.click();
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });
      expect(
        fetcher.mock.calls.some(([url, init]) => url === "/v1/launch-proposals/lp_agent/dismiss" && init?.method === "POST"),
      ).toBe(true);
      expect(morningSection!.textContent).toContain("朝の確認 (2)");
      expect(morningSection!.textContent).not.toContain("dots からの実装提案");
    } finally {
      await act(async () => root.unmount());
      container.remove();
    }
  });
});
