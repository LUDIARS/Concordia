// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { MemoryRouter } from "react-router-dom";
import { SessionRuns, type AnswerText, type Evidence, type RunRow } from "./SessionRuns.js";

// 頼んだ仕事と答えの画面 (spec/feature/session-runs.md 第 9.1 章)。 口の側の守りは native/tests/session_runs_flow_test.cpp で見る。

afterEach(cleanup);

const evidence: Evidence = { repository: "ludiars/runs", ref: "claude/run-1", commit: "a".repeat(40), files: { ref: "claude/run-1-files", commit: "b".repeat(40), count: 1 } };
const row = (id: string, more: Partial<RunRow> = {}): RunRow => ({
  requestId: id, state: "succeeded", reason: null, workflow: { id: "claude-cloud-answer", version: "1" }, service: "claude-cloud", operation: "answer", target: "claude-a",
  createdAt: "2026-12-31T00:00:00.000Z", finishedAt: "2026-12-31T00:05:00.000Z", evidence, answer: { state: "kept", bytes: 90000, cut: true }, ...more,
});
const text = "<b>太字</b> [押す](javascript:alert(1))\n次の行";

function show(runs: RunRow[], at = "/session-runs", answer: unknown = { answer: { state: "kept", bytes: 90000, cut: true, text }, evidence } satisfies AnswerText) {
  const asked: string[] = [];
  const read = vi.fn(async (path: string) => {
    asked.push(path);
    if (path === "") return { runs };
    if (answer instanceof Error) throw answer;
    return answer;
  }) as unknown as Parameters<typeof SessionRuns>[0]["read"];
  render(<MemoryRouter initialEntries={[at]}><SessionRuns read={read} /></MemoryRouter>);
  return asked;
}

describe("SessionRuns", () => {
  it("答えは押した時だけ読み、 書かれた物を動かさずに文字で出す", async () => {
    const asked = show([row("srq_1"), row("srq_2")]);
    const card = await screen.findByRole("article", { name: "srq_1" });
    expect(asked).toEqual([""]);
    fireEvent.click(within(card).getByRole("button", { name: "答えを読む" }));
    const answer = await within(card).findByRole("region", { name: "答え" });
    expect(answer.querySelector("pre")?.textContent).toBe(text);
    expect(answer.querySelector("pre")?.children.length).toBe(0);
    expect(answer.querySelector("a")).toBeNull();
    expect(answer.textContent).toContain("先頭だけ");
    expect(answer.textContent).toContain("正しいかどうかは確かめていません");
    expect(answer.textContent).toContain(`ludiars/runs / claude/run-1-files / ${"b".repeat(40)}`);
    expect(asked).toEqual(["", "/requests/srq_1/answer"]);
    fireEvent.click(within(card).getByRole("button", { name: "閉じる" }));
    expect(within(card).queryByRole("region", { name: "答え" })).toBeNull();
  });

  it("リンクから来たら、 その仕事の答えを開く。 一覧に無い古い仕事でも読める", async () => {
    const asked = show([row("srq_1")], "/session-runs?request=srq_old");
    const card = await screen.findByRole("article", { name: "srq_old" });
    expect((await within(card).findByRole("region", { name: "答え" })).textContent).toContain("次の行");
    expect(asked).toContain("/requests/srq_old/answer");
  });

  it("消した物・残せなかった物・答えの無い仕事を、 取り違えない", async () => {
    show([
      row("srq_1", { answer: { state: "expired", bytes: 10, cut: false } }),
      row("srq_2", { state: "failed", reason: "exit_code", answer: { state: "problem", problem: "not_text" } }),
      row("srq_3", { state: "running", finishedAt: null, evidence: null, answer: null }),
    ]);
    expect((await screen.findByRole("article", { name: "srq_1" })).textContent).toContain("30 日が過ぎたので消しました");
    expect(screen.getByRole("article", { name: "srq_2" }).textContent).toContain("文字のファイルではありませんでした");
    expect(screen.getByRole("article", { name: "srq_3" }).textContent).toContain("動いている");
    expect(screen.queryByRole("button", { name: "答えを読む" })).toBeNull();
  });

  it("読めなければ、 わけを出す", async () => {
    show([row("srq_1")], "/session-runs?request=srq_1", new Error("組織の管理者だけが見られます。"));
    expect((await screen.findByRole("alert")).textContent).toContain("組織の管理者だけ");
  });
});
