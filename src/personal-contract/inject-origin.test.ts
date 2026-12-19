import { describe, expect, it } from "vitest";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import {
  HTTP_SELF_INJECT_SOURCES,
  httpInjectSourceRefusal,
  injectSourceOrigin,
  PROCESS_ONLY_SELF_INJECT_SOURCES,
  personalContractInjectAllowed,
  SELF_INJECT_SOURCES,
  unattendedInputAllowed,
} from "./inject-origin.js";

const OWNER_DISCORD = "111111111";
const OWNER_SLACK = "U0OWNER";
const authority: InputAuthorityResolver = (platform, userId) =>
  (platform === "discord" && userId === OWNER_DISCORD) || (platform === "slack" && userId === OWNER_SLACK) ? "owner" : "other";

describe("self の許可リスト (spec/feature/personal-contract-auto-stop.md)", () => {
  it("一覧を固定する。足すときは spec の表と一緒に直す", () => {
    expect([...SELF_INJECT_SOURCES].sort()).toEqual([
      "auto:handover-handoff",
      "auto:launch-brief",
      "auto:launch-brief-notice",
      "auto:relictor-handoff",
      "auto:session-end",
      "cc-project-rules",
      "cc-session-work-policy",
      "delegation-prompt",
      "discord-enter",
      "discord-enter-fallback",
      "handover-handoff-request",
      "handover-handoff-request-enter",
      "owner-widget",
      "slack-enter-fallback",
      "web-ui",
    ]);
  });

  it("HTTP から名乗れるもの (確認付き) と、プロセスの中だけのものに分けて固定する", () => {
    expect([...HTTP_SELF_INJECT_SOURCES].sort()).toEqual([
      "discord-enter",
      "discord-enter-fallback",
      "owner-widget",
      "slack-enter-fallback",
      "web-ui",
    ]);
    expect([...PROCESS_ONLY_SELF_INJECT_SOURCES].sort()).toEqual([
      "auto:handover-handoff",
      "auto:launch-brief",
      "auto:launch-brief-notice",
      "auto:relictor-handoff",
      "auto:session-end",
      "cc-project-rules",
      "cc-session-work-policy",
      "delegation-prompt",
      "handover-handoff-request",
      "handover-handoff-request-enter",
    ]);
    expect([...SELF_INJECT_SOURCES].sort()).toEqual([...HTTP_SELF_INJECT_SOURCES, ...PROCESS_ONLY_SELF_INJECT_SOURCES].sort());
  });

  it("許可リストの出所は self", () => {
    for (const source of SELF_INJECT_SOURCES) expect(injectSourceOrigin(source, authority)).toBe("self");
  });

  it("持ち主の引継ぎ・再起動の配信は self (持ち主の引継ぎを壊さない)", () => {
    for (const source of ["auto:launch-brief", "auto:launch-brief-notice", "auto:relictor-handoff", "auto:handover-handoff"]) {
      expect(injectSourceOrigin(source, authority)).toBe("self");
    }
  });
});

describe("injectSourceOrigin", () => {
  it("Discord・Slack の発言は持ち主と引き直せたときだけ self", () => {
    expect(injectSourceOrigin(`discord:${OWNER_DISCORD}:chan:msg`, authority)).toBe("self");
    expect(injectSourceOrigin(`discord:${OWNER_DISCORD}`, authority)).toBe("self");
    expect(injectSourceOrigin(`slack:${OWNER_SLACK}:C1:1.2`, authority)).toBe("self");
    expect(injectSourceOrigin("discord:222222222:chan:msg", authority)).toBe("other");
    expect(injectSourceOrigin("slack:U0OTHER:C1", authority)).toBe("other");
    // ID ではない名乗り (Cc 自身の配信) は持ち主にならない。
    expect(injectSourceOrigin("discord:cc-skill", authority)).toBe("other");
    // 判定器が無ければ持ち主はいない (fail-closed)。
    expect(injectSourceOrigin(`discord:${OWNER_DISCORD}:chan:msg`, undefined)).toBe("other");
  });

  it("ID を持たない Discord の出所 (チャンネル/メッセージ) は持ち主の発言として扱わない", () => {
    expect(injectSourceOrigin("discord:123456/789", authority)).toBe("self-automation");
  });

  it("自動処理・連鎖・他人の処理・出所の無い inject は self ではない", () => {
    for (const source of [
      "auto:goal-and-go",
      "auto:stall-nudge",
      "auto:delegation-watchdog",
      "auto:language-guard",
      "auto:control",
      "auto:desk-actio",
      "auto:inquiry",
      "auto:repo-agent-brief",
      "delegation:run-1:watchdog",
      "delegation:run-1:continue",
      "delegation:run-1:status",
      "delegation:run-1:question",
      "taskflow:run-1:decompose",
      "phase-compaction:auto",
      "relay-human:parent:label",
      "revisor",
      "reaction-workflow",
      "discord-reaction-workflow",
      "bug-bounty",
      "management",
      "error-autofix",
      "testing-traffic",
      "unknown-source",
      null,
      undefined,
      "",
    ]) expect(injectSourceOrigin(source, authority)).not.toBe("self");
  });
});

describe("personalContractInjectAllowed", () => {
  const base = { authority, targetRunsOnSeparateAccount: false };

  it("個人契約のセッションには self の inject だけを渡す", () => {
    expect(personalContractInjectAllowed({ ...base, source: `discord:${OWNER_DISCORD}:1:2` })).toBe(true);
    expect(personalContractInjectAllowed({ ...base, source: "web-ui" })).toBe(true);
    expect(personalContractInjectAllowed({ ...base, source: "owner-widget" })).toBe(true);
    expect(personalContractInjectAllowed({ ...base, source: "auto:handover-handoff" })).toBe(true);
    expect(personalContractInjectAllowed({ ...base, source: "discord:222222222:1:2" })).toBe(false);
    expect(personalContractInjectAllowed({ ...base, source: "auto:goal-and-go" })).toBe(false);
    expect(personalContractInjectAllowed({ ...base, source: "reaction-workflow" })).toBe(false);
    expect(personalContractInjectAllowed({ ...base, source: "bug-bounty" })).toBe(false);
    expect(personalContractInjectAllowed({ ...base, source: null })).toBe(false);
  });

  it("個人契約の CLI セッションでないもの (API の相談・別アカウント) には自動処理や他人の発言も渡す (関所は掛けない)", () => {
    expect(personalContractInjectAllowed({ ...base, targetRunsOnSeparateAccount: true, source: "discord:222222222:1:2" })).toBe(true);
  });

  it("別アカウントで動くセッションには自動処理の入力も渡す", () => {
    expect(personalContractInjectAllowed({ ...base, targetRunsOnSeparateAccount: true, source: "auto:goal-and-go" })).toBe(true);
    expect(personalContractInjectAllowed({ ...base, targetRunsOnSeparateAccount: true, source: "bug-bounty" })).toBe(true);
  });
});

describe("unattendedInputAllowed (Genius の自動回答など inject 以外の無人入力)", () => {
  it("別アカウントのセッションにだけ渡す", () => {
    expect(unattendedInputAllowed({ targetRunsOnSeparateAccount: false })).toBe(false);
    expect(unattendedInputAllowed({ targetRunsOnSeparateAccount: true })).toBe(true);
  });
});

describe("httpInjectSourceRefusal (HTTP の受け口での出所の自己申告)", () => {
  const ENTER = "\r";
  const check = (source: string | null, text: string, internal: boolean, widgetCaller = false) =>
    httpInjectSourceRefusal({ source, text, enterKeyText: ENTER, internalActorVerified: internal, widgetCallerVerified: widgetCaller });

  it("owner-widget の出所はウィジェット呼び出し元トークンが一致したときだけ通す", () => {
    expect(check("owner-widget", "hi", false, false)).toEqual({ status: 403, error: "widget_caller_token_required" });
    expect(check("owner-widget", "hi", true, false)).toEqual({ status: 403, error: "widget_caller_token_required" });
    expect(check("owner-widget", "hi", false, true)).toBeNull();
  });

  it("Enter キーの出所は内部トークンが要り、本文が Enter キーそのもののときだけ", () => {
    for (const source of ["discord-enter", "discord-enter-fallback", "slack-enter-fallback"]) {
      expect(check(source, ENTER, true)).toBeNull();
      expect(check(source, ENTER, false)).toEqual({ status: 403, error: "internal_actor_token_required" });
      expect(check(source, "do something", true)).toEqual({ status: 400, error: "enter_source_requires_enter_key" });
    }
  });

  it("持ち主の発言の形は内部トークンが要る", () => {
    expect(check(`discord:${OWNER_DISCORD}:1:2`, "hi", false)).toEqual({ status: 403, error: "internal_actor_token_required" });
    expect(check(`slack:${OWNER_SLACK}:C1`, "hi", false)).toEqual({ status: 403, error: "internal_actor_token_required" });
    expect(check(`discord:${OWNER_DISCORD}:1:2`, "hi", true)).toBeNull();
  });

  it("プロセスの中だけの出所と auto:* は内部トークンが無ければ断る", () => {
    for (const source of [...PROCESS_ONLY_SELF_INJECT_SOURCES, "auto:goal-and-go", "auto:anything", "handover-handoff-request-x"]) {
      expect(check(source, "x", false)).toEqual({ status: 403, error: "process_only_inject_source" });
      expect(check(source, "x", true)).toBeNull();
    }
  });

  it("それ以外 (web-ui は受け口が管理トークンを確かめる・自動処理の出所・出所なし) はここでは断らない", () => {
    for (const source of ["web-ui", "relay-human:p:l", "reaction-workflow", null]) expect(check(source, "x", false)).toBeNull();
  });
});
