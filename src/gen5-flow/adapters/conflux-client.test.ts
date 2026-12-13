import { describe, expect, it, vi } from "vitest";
import {
  GEN5_PERSONAL_CONFLUX_BASE, gen5ConfluxTarget, HttpGen5Conflux, parseConfluxTides, proposeResult,
} from "./conflux-client.js";

describe("Conflux の応答の読み取り (CC-GEN5-DRIVE-05)", () => {
  it("潮流一覧は配列でも {tides} でもよく、 状態を写す", () => {
    expect(parseConfluxTides([{ slug: "a", title: "A", status: "open" }, { title: "slug 無し" }]))
      .toEqual([{ slug: "a", title: "A", state: "open" }]);
    expect(parseConfluxTides({ tides: [{ slug: "b", closedAt: "2026-12-01" }] })).toEqual([{ slug: "b", title: null, state: "closed" }]);
    expect(() => parseConfluxTides({ nope: true })).toThrow();
  });

  it("提案口の状態コードを結果へ写す", () => {
    expect(proposeResult(201, {})).toEqual({ kind: "created" });
    expect(proposeResult(200, {})).toEqual({ kind: "resent" });
    expect(proposeResult(409, { error: "variant_capacity_reached" })).toEqual({ kind: "capacity_reached", message: "variant_capacity_reached" });
    expect(proposeResult(409, { error: "tide_closed" })).toEqual({ kind: "tide_closed", message: "tide_closed" });
    expect(proposeResult(422, { error: "conflux_flow_not_enabled" })).toEqual({ kind: "rejected", message: "conflux_flow_not_enabled" });
    expect(() => proposeResult(503, null)).toThrow();
  });

  it("提案は origin ai と Bearer トークンで送り、 閉じるときは閉じた主体を concordia にする", async () => {
    const fetchImpl = vi.fn(async (_url: string, _init?: RequestInit) => new Response("{}", { status: 201 }));
    const client = new HttpGen5Conflux({ base: "http://127.0.0.1:1", token: "tok" }, fetchImpl as unknown as typeof fetch);
    await client.propose({ proposalId: "p", projectCode: "ICE", title: "t", summary: "s", evidence: ["e"], targetTide: "a" });
    await client.closeTide("ICE", "old", "理由");
    const [proposeUrl, proposeInit] = fetchImpl.mock.calls[0]!;
    expect(proposeUrl).toBe("http://127.0.0.1:1/api/hooks/proposals");
    expect(JSON.parse(String(proposeInit!.body))).toMatchObject({ origin: "ai", targetTide: "a" });
    expect((proposeInit!.headers as Record<string, string>).authorization).toBe("Bearer tok");
    const [closeUrl, closeInit] = fetchImpl.mock.calls[1]!;
    expect(closeUrl).toBe("http://127.0.0.1:1/api/projects/ICE/tides/old/close");
    expect(JSON.parse(String(closeInit!.body))).toEqual({ reason: "理由", origin: "ai", closedBy: "concordia" });
  });

  it("潮流を開く: 既にある (409 duplicate_tide) は ok", async () => {
    const fetchImpl = vi.fn(async () => new Response(JSON.stringify({ error: "duplicate_tide" }), { status: 409 }));
    const client = new HttpGen5Conflux({ base: "http://127.0.0.1:1", token: "tok" }, fetchImpl as unknown as typeof fetch);
    expect(await client.openTide("ICE", { slug: "a", title: "A", concept: "c" })).toEqual({ ok: true });
  });
});

describe("Conflux の宛先 (運用モード)", () => {
  it("フックのトークンがあればそれを使う", () => {
    expect(gen5ConfluxTarget({}, { base: "http://127.0.0.1:9", token: "tok" }, "solo")).toEqual({ base: "http://127.0.0.1:9", token: "tok" });
  });

  it("トークンが無ければ個人運用: 既定の 127.0.0.1:4350 か CONFLUX_URL (loopback http) へトークン無しで送る", () => {
    expect(gen5ConfluxTarget({}, null, "solo")).toEqual({ base: GEN5_PERSONAL_CONFLUX_BASE, token: null });
    expect(gen5ConfluxTarget({ CONFLUX_URL: "http://localhost:4351/" }, null, "solo")).toEqual({ base: "http://localhost:4351", token: null });
  });

  it("組織モードはフックのトークンが必須 (無ければ投げる)。 あればそれを使う", () => {
    expect(() => gen5ConfluxTarget({}, null, "org")).toThrow(/CONCORDIA_GEN5_MODE=org/);
    expect(gen5ConfluxTarget({}, { base: "https://cf.example.com", token: "tok" }, "org")).toEqual({ base: "https://cf.example.com", token: "tok" });
  });

  it("トークン無しで外へは送らない", () => {
    expect(() => gen5ConfluxTarget({ CONFLUX_URL: "https://conflux.example.com" }, null, "solo")).toThrow(/loopback/);
    expect(() => gen5ConfluxTarget({ CONFLUX_URL: "http://10.0.0.5:4350" }, null, "solo")).toThrow(/loopback/);
  });

  it("個人運用では Authorization を付けない", async () => {
    const fetchImpl = vi.fn(async (_url: string, _init?: RequestInit) => new Response("{}", { status: 201 }));
    const client = new HttpGen5Conflux({ base: GEN5_PERSONAL_CONFLUX_BASE, token: null }, fetchImpl as unknown as typeof fetch);
    await client.propose({ proposalId: "p", projectCode: "ICE", title: "t", summary: "s", evidence: [], targetTide: "a" });
    expect((fetchImpl.mock.calls[0]![1]!.headers as Record<string, string>).authorization).toBeUndefined();
  });
});
