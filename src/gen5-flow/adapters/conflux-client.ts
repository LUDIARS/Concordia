/**
 * Conflux の潮流と提案口 (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-05)。
 *
 * - 潮流一覧: `GET /api/projects/:code/tides`
 * - 潮流を開く: `POST /api/projects/:code/tides` `{slug, title, concept}` (409 duplicate_tide は既にあるので ok)
 * - 提案: `POST /api/hooks/proposals` (201 新規 / 200 再送 / 409 variant_capacity_reached / 409 tide_closed)
 * - 潮流を閉じる: `POST /api/projects/:code/tides/:slug/close` `{reason, origin, closedBy}` (冪等)
 * 場所とトークンは既存の Conflux 連携 (readConfluxConfig の CONFLUX_URL / CONFLUX_HOOK_TOKEN)。
 * 応答本文・トークンはログと理由に出さない (理由は Conflux の error code まで)。
 */
import type { Gen5Mode } from "../domain/mode.js";
import type { Gen5ConfluxPort, Gen5ConfluxProposeResult, Gen5ConfluxWriteResult, Gen5TideView } from "../application/driver-ports.js";

const TIMEOUT_MS = 10_000;
/** 応答を読む上限 (潮流一覧が大きすぎても読み切らない)。 */
const MAX_BODY = 1_000_000;

type Json = Record<string, unknown>;

function record(value: unknown): Json | null {
  return typeof value === "object" && value !== null && !Array.isArray(value) ? value as Json : null;
}

const str = (value: unknown): string | null => (typeof value === "string" && value ? value : null);

/** 潮流一覧の応答 (配列か `{tides|items: [...]}`) を Cc の形へ。 slug の無い行は捨てる。 */
export function parseConfluxTides(body: unknown): Gen5TideView[] {
  const root = record(body);
  const list = Array.isArray(body) ? body : Array.isArray(root?.tides) ? root.tides : Array.isArray(root?.items) ? root.items : null;
  if (!list) throw new Error("Invalid Conflux tide list");
  return list.flatMap((item): Gen5TideView[] => {
    const row = record(item);
    const slug = str(row?.slug);
    if (!slug) return [];
    const state = str(row?.state) ?? str(row?.status) ?? (row?.closedAt || row?.closed_at ? "closed" : null);
    return [{ slug, title: str(row?.title), state }];
  });
}

/** 提案口の応答を結果へ。 */
export function proposeResult(status: number, body: unknown): Gen5ConfluxProposeResult {
  if (status === 201) return { kind: "created" };
  if (status === 200) return { kind: "resent" };
  const error = str(record(body)?.error) ?? `HTTP ${status}`;
  if (status === 409 && error === "variant_capacity_reached") return { kind: "capacity_reached", message: error };
  if (status === 409 && error === "tide_closed") return { kind: "tide_closed", message: error };
  if (status >= 500) throw new Error(`Conflux returned HTTP ${status}`);
  return { kind: "rejected", message: error };
}

/** Gen5 の送り手が呼ぶ Conflux。 token が null なら個人運用 (この PC の Conflux へトークン無しで送る)。 */
export interface Gen5ConfluxTarget { base: string; token: string | null }

/** 個人運用の既定 (Conflux/excubitor.catalog.yaml の port 4350)。 */
export const GEN5_PERSONAL_CONFLUX_BASE = "http://127.0.0.1:4350";

const LOOPBACK_HOSTS = new Set(["127.0.0.1", "localhost", "[::1]"]);

/**
 * Gen5 の送り手の Conflux の宛先 (spec/feature/gen5-flow-driver.md「個人運用」)。
 * - CONFLUX_URL と CONFLUX_HOOK_TOKEN が揃っていれば (readConfluxConfig の hook) それを使う。
 * - 組織モード (org) でトークンが無ければ投げる (中継できないのに黙って回さない)。
 * - ソロモード (solo) でトークンが無ければ個人運用: CONFLUX_URL (無ければ既定の 127.0.0.1:4350) へトークン無しで送る。
 *   Conflux はトークン未設定なら loopback のトークン無し要求だけを受けるので、宛先は loopback の http に限る。
 */
export function gen5ConfluxTarget(
  env: NodeJS.ProcessEnv, hook: { base: string; token: string } | null, mode: Gen5Mode,
): Gen5ConfluxTarget {
  if (hook) return { base: hook.base, token: hook.token };
  if (mode === "org") throw new Error("CONCORDIA_GEN5_MODE=org requires CONFLUX_URL and CONFLUX_HOOK_TOKEN");
  const raw = env.CONFLUX_URL?.trim() || GEN5_PERSONAL_CONFLUX_BASE;
  let url: URL;
  try { url = new URL(raw); } catch { throw new Error("Invalid CONFLUX_URL"); }
  if (url.protocol !== "http:" || !LOOPBACK_HOSTS.has(url.hostname) || url.username || url.password || url.search || url.hash) {
    throw new Error("CONFLUX_URL without CONFLUX_HOOK_TOKEN must be a loopback http address (personal use)");
  }
  return { base: url.href.replace(/\/+$/, ""), token: null };
}

export class HttpGen5Conflux implements Gen5ConfluxPort {
  constructor(
    private readonly hook: Gen5ConfluxTarget,
    private readonly fetchImpl: typeof fetch = fetch,
  ) {}

  async tides(confluxProject: string): Promise<Gen5TideView[]> {
    const { status, body } = await this.send("GET", `/api/projects/${encodeURIComponent(confluxProject)}/tides`);
    if (status !== 200) throw new Error(`Conflux returned HTTP ${status}`);
    return parseConfluxTides(body);
  }

  async openTide(confluxProject: string, input: { slug: string; title: string; concept: string }): Promise<Gen5ConfluxWriteResult> {
    const { status, body } = await this.send("POST", `/api/projects/${encodeURIComponent(confluxProject)}/tides`, input);
    if (status === 200 || status === 201) return { ok: true };
    const error = str(record(body)?.error) ?? `HTTP ${status}`;
    if (status === 409 && error === "duplicate_tide") return { ok: true };
    return { ok: false, message: error };
  }

  async propose(input: {
    proposalId: string; projectCode: string; title: string; summary: string; evidence: string[]; targetTide: string;
  }): Promise<Gen5ConfluxProposeResult> {
    const { status, body } = await this.send("POST", "/api/hooks/proposals", { ...input, origin: "ai" });
    return proposeResult(status, body);
  }

  async closeTide(confluxProject: string, slug: string, reason: string): Promise<Gen5ConfluxWriteResult> {
    const { status, body } = await this.send("POST",
      `/api/projects/${encodeURIComponent(confluxProject)}/tides/${encodeURIComponent(slug)}/close`,
      { reason, origin: "ai", closedBy: "concordia" });
    if (status >= 200 && status < 300) return { ok: true };
    return { ok: false, message: str(record(body)?.error) ?? `HTTP ${status}` };
  }

  private async send(method: "GET" | "POST", path: string, payload?: unknown): Promise<{ status: number; body: unknown }> {
    const response = await this.fetchImpl(`${this.hook.base}${path}`, {
      method, redirect: "error", signal: AbortSignal.timeout(TIMEOUT_MS),
      headers: {
        accept: "application/json",
        ...(this.hook.token === null ? {} : { authorization: `Bearer ${this.hook.token}` }),
        ...(payload === undefined ? {} : { "content-type": "application/json; charset=utf-8" }),
      },
      ...(payload === undefined ? {} : { body: JSON.stringify(payload) }),
    });
    const text = await response.text();
    if (text.length > MAX_BODY) return { status: response.status, body: null };
    let body: unknown = null;
    try { body = text ? JSON.parse(text) : null; } catch { body = null; }
    return { status: response.status, body };
  }
}
