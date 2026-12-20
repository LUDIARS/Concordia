import { describe, expect, it } from "vitest";
import {
  decideHqProposalStatusUpdate,
  decideSiteProposalForward,
  listLaunchExecutionTargets,
} from "./site-target-policy.js";

describe("site-target-policy (段 8 本社側遷移ポリシー)", () => {
  it("decideSiteProposalForward (C-2404): pending/launch_failed は forward、同一拠点 site_pending は replay、別拠点や終端は conflict", () => {
    expect(decideSiteProposalForward({ state: "pending", target_site_id: null }, "site-a")).toEqual({
      action: "forward",
    });
    expect(decideSiteProposalForward({ state: "launch_failed", target_site_id: "site-a" }, "site-b")).toEqual({
      action: "forward",
    });
    expect(decideSiteProposalForward({ state: "site_pending", target_site_id: "site-a" }, "site-a")).toEqual({
      action: "replay",
    });
    expect(decideSiteProposalForward({ state: "site_pending", target_site_id: "site-a" }, "site-b")).toEqual({
      action: "conflict",
      state: "site_pending",
    });
    expect(decideSiteProposalForward({ state: "approved", target_site_id: "site-a" }, "site-a")).toEqual({
      action: "replay",
    });
    expect(decideSiteProposalForward({ state: "launched", target_site_id: "site-a" }, "site-a")).toEqual({
      action: "replay",
    });
    expect(decideSiteProposalForward({ state: "dismissed", target_site_id: "site-a" }, "site-a")).toEqual({
      action: "conflict",
      state: "dismissed",
    });
    expect(decideSiteProposalForward({ state: "expired", target_site_id: "site-a" }, "site-a")).toEqual({
      action: "conflict",
      state: "expired",
    });
  });

  it("decideHqProposalStatusUpdate (C-2403): 転送先と一致する拠点からの遷移のみ受理し、別拠点・終端巻き戻しを拒否し、本社券を作らない", () => {
    const baseReport = {
      site_proposal_id: "lp_site_1",
      error: null,
      dismiss_reason: null,
    };

    // 別拠点からのなりすまし通知は拒否
    expect(
      decideHqProposalStatusUpdate(
        { state: "site_pending", target_site_id: "site-a" },
        { ...baseReport, state: "launched" },
        "site-b",
      ),
    ).toEqual({ apply: false, reason: "site_mismatch", createsHqTicket: false });

    // 本社ローカル提案 (target_site_id=null) への通知も拒否
    expect(
      decideHqProposalStatusUpdate(
        { state: "pending", target_site_id: null },
        { ...baseReport, state: "launched" },
        "site-a",
      ),
    ).toEqual({ apply: false, reason: "site_mismatch", createsHqTicket: false });

    // site_pending -> pending (site_proposal_id だけ記録し、本社側は site_pending を保つ)
    expect(
      decideHqProposalStatusUpdate(
        { state: "site_pending", target_site_id: "site-a" },
        { ...baseReport, state: "pending" },
        "site-a",
      ),
    ).toEqual({
      apply: true,
      nextState: "site_pending",
      siteProposalId: "lp_site_1",
      launchError: null,
      dismissReason: null,
      createsHqTicket: false,
    });

    // site_pending -> approved -> launched
    expect(
      decideHqProposalStatusUpdate(
        { state: "site_pending", target_site_id: "site-a" },
        { ...baseReport, state: "approved" },
        "site-a",
      ),
    ).toMatchObject({ apply: true, nextState: "approved", createsHqTicket: false });

    expect(
      decideHqProposalStatusUpdate(
        { state: "approved", target_site_id: "site-a" },
        { ...baseReport, state: "launched" },
        "site-a",
      ),
    ).toMatchObject({ apply: true, nextState: "launched", createsHqTicket: false });

    // site_pending -> launch_failed / dismissed / expired
    expect(
      decideHqProposalStatusUpdate(
        { state: "site_pending", target_site_id: "site-a" },
        { ...baseReport, state: "launch_failed", error: "site cwd missing" },
        "site-a",
      ),
    ).toMatchObject({ apply: true, nextState: "launch_failed", launchError: "site cwd missing", createsHqTicket: false });

    expect(
      decideHqProposalStatusUpdate(
        { state: "site_pending", target_site_id: "site-a" },
        { ...baseReport, state: "dismissed", dismiss_reason: "拠点側で見送り" },
        "site-a",
      ),
    ).toMatchObject({ apply: true, nextState: "dismissed", dismissReason: "拠点側で見送り", createsHqTicket: false });

    expect(
      decideHqProposalStatusUpdate(
        { state: "site_pending", target_site_id: "site-a" },
        { ...baseReport, state: "expired" },
        "site-a",
      ),
    ).toMatchObject({ apply: true, nextState: "expired", createsHqTicket: false });

    // 終端状態 (launched / dismissed / expired) からの巻き戻しは拒否
    for (const terminal of ["launched", "dismissed", "expired"] as const) {
      expect(
        decideHqProposalStatusUpdate(
          { state: terminal, target_site_id: "site-a" },
          { ...baseReport, state: "pending" },
          "site-a",
        ),
      ).toEqual({ apply: false, reason: "already_terminal", createsHqTicket: false });
    }
  });

  it("listLaunchExecutionTargets は本社 PC を先頭に置き、続けて拠点一覧を返す", () => {
    const targets = listLaunchExecutionTargets([
      { target: "site:site-a", kind: "site", label: "Site A (site-a)", site_id: "site-a", selectable: true, reason: null },
      { target: "site:site-b", kind: "site", label: "Site B (site-b)", site_id: "site-b", selectable: false, reason: "site_disconnected" },
    ]);
    expect(targets.map((t) => [t.target, t.selectable])).toEqual([
      ["hq-pc", true],
      ["site:site-a", true],
      ["site:site-b", false],
    ]);
  });
});
