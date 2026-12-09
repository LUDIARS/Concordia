import { describe, expect, it } from "vitest";
import {
  isSubsidiaryAllowedCommand,
  isSubsidiaryAllowedInteraction,
  isSubsidiarySessionSurface,
} from "./subsidiary-scope.js";

/** customId だけを持つ最小 interaction (dispatch は形で判定する)。 */
function surface(customId: string, opts: { button?: boolean } = {}) {
  return {
    type: 3,
    customId,
    isButton: () => opts.button ?? true,
    isAutocomplete: () => false,
    isRepliable: () => true,
  } as never;
}

describe("子会社 guild で使えるコマンド", () => {
  it("ch_name だけを許す (/spawn は 2026-09-02 に禁止 — 起動は Session forum 一本)", () => {
    expect(isSubsidiaryAllowedCommand("spawn")).toBe(false);
    expect(isSubsidiaryAllowedCommand("ch_name")).toBe(true);
  });

  it.each(["end-session", "ex-run", "ex-reboot", "prs", "co-relictor", "project-code"])(
    "本社運営のコマンド %s は出さない",
    (name) => {
      expect(isSubsidiaryAllowedCommand(name)).toBe(false);
    },
  );

  it("プライベート相談 /consult は出す (2026-10-01、 子会社の相談窓口)", () => {
    expect(isSubsidiaryAllowedCommand("consult")).toBe(true);
    expect(isSubsidiaryAllowedInteraction({ commandName: "consult" } as never)).toBe(true);
  });

  it("相談の受付モーダルと承認ボタンは通し、 公開候補の面は通さない", () => {
    expect(isSubsidiarySessionSurface(surface("consult:modal:dept_1", { button: false }))).toBe(true);
    expect(isSubsidiarySessionSurface(surface("consult:approve:pc_1"))).toBe(true);
    // 閉じた相談の再開・削除 (2026-10-06: 入れ忘れで「このサーバではこの操作は利用できません」になっていた)。
    expect(isSubsidiarySessionSurface(surface("consult:resume:pc_1"))).toBe(true);
    expect(isSubsidiarySessionSurface(surface("consult:delete:pc_1"))).toBe(true);
    expect(isSubsidiarySessionSurface(surface("consult:pub:approve:pub_1"))).toBe(false);
    expect(isSubsidiarySessionSurface(surface("consult:pubedit:pub_1", { button: false }))).toBe(false);
  });

  it("バグ報告 /bug とその受付モーダルは出す (2026-10-02、 bug-bounty.md §3)", () => {
    expect(isSubsidiaryAllowedCommand("bug")).toBe(true);
    expect(isSubsidiaryAllowedInteraction({ commandName: "bug" } as never)).toBe(true);
    expect(isSubsidiarySessionSurface(surface("bounty:modal:report", { button: false }))).toBe(true);
  });

  it("予算切れの「再開」ボタンは外したので通さない (org-key-budget.md §11.1 の B10)", () => {
    expect(isSubsidiarySessionSurface(surface("budget:resume:lictor-1"))).toBe(false);
  });

  it("コマンド interaction はコマンド名で判定する", () => {
    expect(isSubsidiaryAllowedInteraction({ commandName: "spawn" } as never)).toBe(false);
    expect(isSubsidiaryAllowedInteraction({ commandName: "prs" } as never)).toBe(false);
  });
});

describe("子会社 guild で使える操作面", () => {
  it.each([
    ["q:12:0", "AskUserQuestion の選択"],
    ["qsel:12", "AskUserQuestion の 6 件以上の選択"],
    ["qmul:12", "AskUserQuestion の複数選択"],
    ["qoth:12", "AskUserQuestion のその他"],
    ["qothm:12", "AskUserQuestion のその他 modal"],
    ["perm:allow:tok", "セッションの許可要求"],
    ["context:compact:s1", "context 圧縮"],
    ["dirplan:approve:1", "プラン判断"],
    ["forum-spawn-intake:project:thread-1", "不足情報の回答"],
  ])("セッション面 %s は許す (%s)", (customId) => {
    expect(isSubsidiarySessionSurface(surface(customId))).toBe(true);
    expect(isSubsidiaryAllowedInteraction(surface(customId))).toBe(true);
  });

  it.each([
    ["ctrl:spawn:codex", "コントロールパネル"],
    ["ctrl:end-session", "コントロールパネル"],
    ["pr:submit:s1", "PR 操作パネル"],
    ["team-admin:suspend:t1", "チーム管理"],
    ["test:start:surface-1", "Test forum の操作"],
  ])("本社運営の面 %s は出さない (%s)", (customId) => {
    expect(isSubsidiarySessionSurface(surface(customId, { button: false }))).toBe(false);
    expect(isSubsidiaryAllowedInteraction(surface(customId, { button: false }))).toBe(false);
  });

  it("customId を持たない interaction は面として許さない", () => {
    expect(isSubsidiarySessionSurface({ type: 1, isButton: () => false } as never)).toBe(false);
  });
});
