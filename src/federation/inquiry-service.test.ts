import { describe, expect, it } from "vitest";
import type { FederationFrameInput, FederationInquiryRequestFrame, FederationInquiryResultFrame } from "./protocol.js";
import { FEDERATION_PROTOCOL_VERSION } from "./protocol.js";
import { createInquiryService, type InquiryService } from "./inquiry-service.js";
import type { InquiryRunner } from "./inquiry-runner.js";

const quietLog = { info: () => {}, warn: () => {} };
const OWNER = { platform: "discord" as const, user_id: "333333333333333333" };

function runnerFor(name: string, calls: string[]): InquiryRunner {
  return async (request) => {
    calls.push(`${name}<-${request.origin}:${request.prompt}`);
    return { ok: true, output: `${name} answered ${request.prompt}`, error: null, durationMs: 5 };
  };
}

/** 本社 1 + 拠点 2 (site1 / aws) を、 WS の代わりに非同期の関数呼び出しでつなぐ。 */
function federation(opts: { online?: string[]; siteRunners?: boolean; ownersDeclared?: boolean } = {}) {
  const online = new Set(opts.online ?? ["site1", "aws"]);
  const calls: string[] = [];
  const services: Record<string, InquiryService> = {};
  const deliver = (fn: () => void) => { setTimeout(fn, 0); };
  const asFrame = <T>(frame: FederationFrameInput) => ({ ...frame, v: FEDERATION_PROTOCOL_VERSION }) as T;

  services.hq = createInquiryService({
    role: () => ({ kind: "hq" }),
    sendToSite: (siteId, frame) => {
      if (!online.has(siteId)) return false;
      deliver(() => frame.type === "inquiry-request"
        ? services[siteId]!.onHqRequest(asFrame<FederationInquiryRequestFrame>(frame))
        : services[siteId]!.onHqResult(asFrame<FederationInquiryResultFrame>(frame)));
      return true;
    },
    sendToHq: () => false,
    isActiveSite: (id) => id === "site1" || id === "aws",
    isConnected: (id) => online.has(id),
    runner: () => runnerFor("hq", calls),
    siteOwners: () => (opts.ownersDeclared === false ? null : [OWNER]),
    log: quietLog,
  });
  for (const siteId of ["site1", "aws"]) {
    services[siteId] = createInquiryService({
      role: () => ({ kind: "site", siteId }),
      sendToSite: () => false,
      sendToHq: (frame) => {
        if (!online.has(siteId)) return false;
        deliver(() => frame.type === "inquiry-request"
          ? services.hq!.onSiteRequest(siteId, asFrame<FederationInquiryRequestFrame>(frame))
          : services.hq!.onSiteResult(siteId, asFrame<FederationInquiryResultFrame>(frame)));
        return true;
      },
      isActiveSite: () => false,
      isConnected: () => false,
      runner: () => opts.siteRunners === false ? null : runnerFor(siteId, calls),
      siteOwners: () => null,
      log: quietLog,
    });
  }
  return { services, calls };
}

describe("inquiry service", () => {
  it("HQ asks a site and receives its answer", async () => {
    const { services, calls } = federation();
    const outcome = await services.hq!.request({ target: "site1", prompt: "ログを見て" });
    expect(outcome).toMatchObject({ ok: true, executedBy: "site1", output: "site1 answered ログを見て" });
    expect(calls).toEqual(["site1<-hq:ログを見て"]);
  });

  it("a site asks HQ", async () => {
    const { services, calls } = federation();
    const outcome = await services.site1!.request({ target: "hq", prompt: "版は?", actor: OWNER });
    expect(outcome).toMatchObject({ ok: true, executedBy: "hq" });
    expect(calls).toEqual(["hq<-site1:版は?"]);
  });

  it("a site asks another site through HQ", async () => {
    const { services, calls } = federation();
    const outcome = await services.aws!.request({ target: "site1", prompt: "状態", actor: OWNER });
    expect(outcome).toMatchObject({ ok: true, executedBy: "site1", output: "site1 answered 状態" });
    expect(calls).toEqual(["site1<-aws:状態"]);
  });

  it("HQ refuses to relay or run a site's request unless the requester is a declared owner of the origin site (再レビュー 中 2)", async () => {
    const { services, calls } = federation();
    expect(await services.aws!.request({ target: "site1", prompt: "x" })).toMatchObject({ ok: false, error: expect.stringContaining("refused at HQ") });
    expect(await services.aws!.request({ target: "hq", prompt: "x", actor: { platform: "discord", user_id: "555555555555555555" } }))
      .toMatchObject({ ok: false, error: expect.stringContaining("not a declared owner") });
    const undeclared = federation({ ownersDeclared: false });
    expect(await undeclared.services.aws!.request({ target: "hq", prompt: "x", actor: OWNER })).toMatchObject({ ok: false });
    expect(calls).toEqual([]);
    expect(undeclared.calls).toEqual([]);
  });

  it("runs locally when a site targets itself", async () => {
    const { services, calls } = federation();
    expect((await services.site1!.request({ target: "site1", prompt: "x" })).executedBy).toBe("site1");
    expect(calls).toEqual(["site1<-site1:x"]);
  });

  it("reports an offline target without waiting for the timeout", async () => {
    const { services } = federation({ online: ["aws"] });
    const fromHq = await services.hq!.request({ target: "site1", prompt: "x" });
    expect(fromHq).toMatchObject({ ok: false, error: "site is offline: site1" });
    const fromSite = await services.aws!.request({ target: "site1", prompt: "x", actor: OWNER });
    expect(fromSite).toMatchObject({ ok: false, error: "site is offline: site1" });
  });

  it("returns the target's error when it has no runner", async () => {
    const { services } = federation({ siteRunners: false });
    const outcome = await services.hq!.request({ target: "aws", prompt: "x" });
    expect(outcome).toMatchObject({ ok: false, executedBy: "aws", error: "inquiry runner is unavailable on this Concordia" });
  });

  it("ignores a result from a site other than the target", async () => {
    const { services } = federation();
    const pending = services.hq!.request({ target: "site1", prompt: "x" });
    services.hq!.onSiteResult("aws", {
      v: FEDERATION_PROTOCOL_VERSION, type: "inquiry-result", request_id: "unknown", ok: true, output: "forged", executed_by: "aws",
    });
    expect((await pending).output).toBe("site1 answered x");
  });

  it("fails pending inquiries when the link drops", async () => {
    const services = createInquiryService({
      role: () => ({ kind: "site", siteId: "site1" }),
      sendToSite: () => false,
      sendToHq: () => true,
      isActiveSite: () => false,
      isConnected: () => false,
      runner: () => null,
      siteOwners: () => null,
      log: quietLog,
    });
    const pending = services.request({ target: "hq", prompt: "x", timeoutSec: 30 });
    services.failAll("HQ link closed");
    expect(await pending).toMatchObject({ ok: false, error: "HQ link closed" });
  });
});
