import { describe, expect, it } from "vitest";
import {
  eventProjectAliases, gen5ServiceState, judgeGen5Cycle, judgeGen5Steps, mergeReturnSignals, projectGen5Services,
  resolveGen5ProjectCode, unknownGen5Steps, type Gen5Signal,
} from "./status.js";
import { GEN5_SERVICES, GEN5_STEPS, stepOfSignal } from "./steps.js";

const MIN = 60_000;
const NOW = 10_000 * MIN;

function signal(source: string, kind: string, minutesAgo: number, seq: number | null = 1): Gen5Signal {
  const at = NOW - minutesAgo * MIN;
  return { seq, source, kind, summary: `${source}:${kind}`, observed_at: at, received_at: at };
}

function stateOf(steps: ReturnType<typeof judgeGen5Steps>["steps"], id: number) {
  return steps.find((step) => step.id === id)!.state;
}

describe("GEN5_STEPS (CC-GEN5-STATUS-01)", () => {
  it("8 ステップを id 昇順で持ち、 シグナルは source:kind の形", () => {
    expect(GEN5_STEPS.map((step) => step.id)).toEqual([1, 2, 3, 4, 5, 6, 7, 8]);
    for (const step of GEN5_STEPS) {
      expect(step.signals.length).toBeGreaterThan(0);
      for (const s of step.signals) expect(s).toMatch(/^[a-z][a-z0-9-]*:[a-z0-9_-]+$/);
      expect(step.stalledAfterMinutes).toBeGreaterThan(0);
    }
  });
});

describe("judgeGen5Steps (CC-GEN5-STATUS-02)", () => {
  it("シグナルが無ければ全部 no_signal で current_step は null", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [], NOW);
    expect(result.current_step).toBeNull();
    expect(result.steps.every((step) => step.state === "no_signal" && step.last_event === null)).toBe(true);
  });

  it("表に無いシグナルは無視する", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [signal("cf", "discussion", 1)], NOW);
    expect(result.current_step).toBeNull();
  });

  it("最新のシグナルのステップが current。 時間内は active、 超えた current は stalled、 それ以外は idle", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [
      signal("ig", "playtest-review", 3000, 1), // step 1: 古い → idle
      signal("cf", "build", 2000, 2),           // step 5: current、 1440 分超え → stalled
    ], NOW);
    expect(result.current_step).toBe(5);
    expect(stateOf(result.steps, 1)).toBe("idle");
    expect(stateOf(result.steps, 5)).toBe("stalled");
    expect(stateOf(result.steps, 2)).toBe("no_signal");
  });

  it("時間内なら current でなくても active", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [signal("ig", "playtest-review", 10, 1), signal("cf", "rating", 5, 2)], NOW);
    expect(result.current_step).toBe(2);
    expect(stateOf(result.steps, 1)).toBe("active");
    expect(stateOf(result.steps, 2)).toBe("active");
  });

  it("ステップの last_event は同じステップの中で最も新しいもの", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [signal("cf", "comment", 50, 3), signal("cf", "rating", 20, 4)], NOW);
    expect(result.steps.find((step) => step.id === 2)!.last_event).toMatchObject({ kind: "rating", seq: 4 });
  });

  it("同じ記録が 2 つのステップにあるときは後のステップが current", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [signal("di", "improvement_proposal", 1, 9)], NOW);
    expect(result.current_step).toBe(4);
    expect(stateOf(result.steps, 3)).toBe("active");
    expect(stateOf(result.steps, 4)).toBe("active");
  });

  it("同時刻なら seq が大きい方が新しい", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [signal("cf", "build", 5, 8), signal("ig", "playtest-review", 5, 7)], NOW);
    expect(result.current_step).toBe(5);
  });

  it("observed_at が未来でも active", () => {
    const result = judgeGen5Steps(GEN5_STEPS, [signal("ig", "playtest-review", -30)], NOW);
    expect(stateOf(result.steps, 1)).toBe("active");
  });

  it("読めなかったときは unknown で、 no_signal にしない", () => {
    const result = unknownGen5Steps(GEN5_STEPS);
    expect(result.current_step).toBeNull();
    expect(result.steps.every((step) => step.state === "unknown")).toBe(true);
  });
});

describe("mergeReturnSignals (CC-GEN5-STATUS-01)", () => {
  const record = (status: string, at: number) => ({
    status, merge_commit_sha: "0123456789abcdef0123", branch: "main", reason: status === "disabled" ? "not enabled" : null, observed_at: at,
  });

  it("受付台帳の記録はどの status でもステップ 8 (審査中の 7 と区別する、 CC-GEN5-DRIVE-06)", () => {
    const signals = mergeReturnSignals({ any: record("disabled", 200), queued: record("queued", 100) });
    expect(signals).toEqual([
      expect.objectContaining({ seq: null, source: "merge-return", kind: "observed", observed_at: 200, received_at: 200 }),
      expect.objectContaining({ seq: null, source: "merge-return", kind: "queued", observed_at: 100 }),
    ]);
    expect(signals[0]!.summary).toBe("disabled 0123456789ab (main): not enabled");
    const judged = judgeGen5Steps(GEN5_STEPS, signals, 300);
    expect(judged.current_step).toBe(8);
    expect(stateOf(judged.steps, 8)).toBe("active");
    expect(stateOf(judged.steps, 7)).toBe("no_signal");
  });

  it("記録が無ければシグナルも無い", () => {
    expect(mergeReturnSignals({ any: null, queued: null })).toEqual([]);
  });
});

describe("プロジェクトコードの照合 (CC-GEN5-STATUS-03)", () => {
  const registered = [{ code: "ICE", project: "ICE" }, { code: "Mn", project: "Manus" }, { code: "MN", project: "MakaiNui" }];

  it("完全一致、 大小違いが 1 件に決まるとき、 決まらないとき", () => {
    expect(resolveGen5ProjectCode("ICE", registered)).toBe("ICE");
    expect(resolveGen5ProjectCode("ice", registered)).toBe("ICE");
    expect(resolveGen5ProjectCode("mn", registered)).toBeNull();
    expect(resolveGen5ProjectCode("Mn", registered)).toBe("Mn");
    expect(resolveGen5ProjectCode("nope", registered)).toBeNull();
  });

  it("変更列の別の綴りをこのプロジェクトに寄せ、 曖昧な綴りは寄せない", () => {
    expect(eventProjectAliases("ICE", ["ice", "ICE", "mn", "other"], registered).sort()).toEqual(["ICE", "ice"]);
    expect(eventProjectAliases("Mn", ["mn", "Mn"], registered)).toEqual(["Mn"]);
  });
});

describe("サービス (CC-GEN5-STATUS-04)", () => {
  it("Excubitor の状態を写し、 catalog に無いものは not_registered", () => {
    expect(gen5ServiceState("running")).toBe("running");
    expect(gen5ServiceState("crashed")).toBe("crashed");
    expect(gen5ServiceState("starting")).toBe("unknown");
    const items = projectGen5Services(GEN5_SERVICES, [
      { code: "ingenium", name: "Ingenium", state: "stopped" },
      { code: "unrelated", name: "x", state: "running" },
    ]);
    expect(items.map((item) => item.code)).toEqual(GEN5_SERVICES.map((service) => service.code));
    expect(items[0]).toEqual({ code: "ingenium", name: "Ingenium", state: "stopped", gen5_steps: [1, 2, 8] });
    expect(items.find((item) => item.code === "conflux")).toEqual({ code: "conflux", name: null, state: "not_registered", gen5_steps: [5] });
  });
});

describe("stepOfSignal (CC-GEN5-DRIVE-02/06)", () => {
  it("2 つのステップにあるシグナルは後のステップ、 表に無い・段階と周回は null", () => {
    expect(stepOfSignal("ig", "feedback-stacked")).toBe(2);
    expect(stepOfSignal("di", "improvement_proposal")).toBe(4);
    expect(stepOfSignal("cf", "tide-closed")).toBe(5);
    expect(stepOfSignal("cc", "gen5-review-started")).toBe(7);
    expect(stepOfSignal("cc", "gen5-review-verdict")).toBe(7);
    expect(stepOfSignal("merge-return", "observed")).toBe(8);
    expect(stepOfSignal("cc", "gen5-replay-started")).toBe(8);
    expect(stepOfSignal("cc", "gen5-stage")).toBeNull();
    expect(stepOfSignal("cc", "gen5-cycle")).toBeNull();
    expect(stepOfSignal("cc", "request_queued")).toBeNull();
  });

  it("段階と周回の記録はどのステップのシグナルにもない", () => {
    for (const step of GEN5_STEPS) {
      expect(step.signals).not.toContain("cc:gen5-stage");
      expect(step.signals).not.toContain("cc:gen5-cycle");
    }
  });
});

describe("judgeGen5Cycle (C1 の cycle)", () => {
  it("最後の cc:gen5-cycle の番号と時刻。 無ければ null", () => {
    expect(judgeGen5Cycle([signal("ig", "playtest-review", 1)])).toBeNull();
    const cycle = { ...signal("cc", "gen5-cycle", 5, 9), summary: "周回 3 を開始 (8→1)" };
    expect(judgeGen5Cycle([cycle])).toEqual({ number: 3, started_at: NOW - 5 * MIN });
  });

  it("読めない summary は null (番号を作らない)", () => {
    expect(judgeGen5Cycle([{ ...signal("cc", "gen5-cycle", 5), summary: "壊れた" }])).toBeNull();
  });
});
