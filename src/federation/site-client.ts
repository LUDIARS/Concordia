/**
 * 連合クライアント (拠点側)。拠点 → 本社への outbound WS 接続を維持する。
 *
 * - 接続後すぐ hello を送り、welcome を受けてから link 確立とみなす。
 * - event フレームは onEvent へ渡し、受領した seq を ack する (Phase 1 では
 *   payload の解釈はしない — 設定配布 / ルーティングは Phase 2+)。
 * - 切断時は指数バックオフ (1s → 2 倍 → 上限 60s、welcome 成功でリセット)。
 * - 拠点間はマシンを跨ぐため、平文 ws:// は loopback と tailnet (WireGuard で暗号化) の IP 宛てだけ許す。
 *   それ以外は TLS をトンネル / 逆プロキシで終端した wss:// を指す (transport-policy.ts)。
 */

import { WebSocket } from "ws";
import { randomUUID } from "node:crypto";
import { reportError } from "../errors.js";
import { createChildLogger } from "../shared/logger.js";
import {
  FEDERATION_PROTOCOL_VERSION,
  parseFederationFrame,
  serializeFederationFrame,
} from "./protocol.js";
import {
  defaultFederationConfigCachePath,
  readFederationConfigCache,
  writeFederationConfigCache,
} from "./config-cache.js";
import type { FederationConfigSnapshot } from "./protocol.js";
import type {
  FederationEgressQuestion,
  FederationEgressResultFrame,
  FederationFrameInput,
  FederationInquiryRequestFrame,
  FederationInquiryResultFrame,
  FederationMirrorOpenResultFrame,
  FederationProposalOfferFrame,
} from "./protocol.js";
import { hqUrlTransportError } from "./transport-policy.js";
import type { FederationActor } from "./site-actor.js";

const log = createChildLogger("federation/site");

const BACKOFF_INITIAL_MS = 1_000;
const BACKOFF_MAX_MS = 60_000;
/**
 * 本社からの受信が途絶えたと見切るまでの時間。本社は 25 秒間隔で ping を撃つので、
 * 3 周期弱を無音で過ごしたら経路が死んでいる。TCP の半開 (経路断・本社の異常終了) は
 * close イベントを起こさないため、これが無いと拠点側は「接続中」のまま永久に
 * 再接続しない (OS の keepalive は既定 2 時間)。
 */
const HQ_IDLE_TIMEOUT_MS = 70_000;
const HQ_IDLE_CHECK_MS = 10_000;
const EGRESS_TIMEOUT_MS = 30_000;

export interface FederationSiteClientDeps {
  hqUrl: string;
  siteId: string;
  token: string;
  /** hello で名乗る拠点バージョン。 */
  siteVersion: string;
  /** OS platform used for template resolution at HQ. */
  platform?: "win32" | "darwin";
  /**
   * 拠点の持ち主の写し (SPEC-FED-OWNER-CHECK)。 hello で本社へ名乗り、 本社は起動・注入・回答の前に照合する。
   * 未注入・空なら名乗らない (本社はこの拠点へ AI 実行系の指令を渡さない)。
   */
  ownerIds?: () => readonly FederationActor[];
  onEvent?: (payload: unknown, seq: number) => void;
  /** welcome 受信 (link 確立) 通知。テスト / 起動ログ用。 */
  onLinked?: (info: { hqVersion: string; pendingEvents: number }) => void;
  /** 本社設定の更新通知。キャッシュ起動値も link 前に一度渡す。 */
  onConfig?: (config: FederationConfigSnapshot) => void;
  /** 本社からのワンショット調査依頼 / 結果 (SPEC-FED-INQUIRY)。 */
  onInquiryRequest?: (request: FederationInquiryRequestFrame) => void;
  onInquiryResult?: (result: FederationInquiryResultFrame) => void;
  /** 本社からの実装カード提案転送 (段 8、AI を動かさず拠点の提案に積むのみ)。 */
  onProposalOffer?: (offer: FederationProposalOfferFrame) => void;
  /** リンク断 (再接続前)。 待ち合わせ中の依頼を失敗で解くため。 */
  onUnlinked?: () => void;
  /** テストまたは埋め込み時の保存先。未指定なら cwd の固定キャッシュ。 */
  configCachePath?: string;
}

/** 拠点 → 本社の発言依頼。 username 以降は通常セッションと同じ見た目にするための任意項目。 */
export interface FederationSiteEgressInput {
  requestId?: string;
  guildId: string;
  channelId: string;
  text: string;
  username?: string;
  avatarUrl?: string;
  mentionRequester?: boolean;
  question?: FederationEgressQuestion;
  /** 本社メッセージに ✅ を付けてもらう (投稿はしない)。 */
  ackMessageId?: string;
}

export interface FederationSiteClientHandle {
  stop(): void;
  isLinked(): boolean;
  getConfig(): FederationConfigSnapshot | null;
  requestEgress(input: FederationSiteEgressInput): Promise<FederationEgressResultFrame>;
  /** 拠点のセッションを映す投稿を本社の Session フォーラムに立ててもらう (SPEC-FED-SITE-SESSION-MIRROR)。 */
  requestMirrorOpen(input: { sessionId: string; title: string; text: string }): Promise<FederationMirrorOpenResultFrame>;
  /** link 中なら本社へ直接フレームを送る (outbox を使わない)。 */
  send(frame: FederationFrameInput): boolean;
}

/**
 * 平文 ws:// は loopback か tailnet の IP 宛てだけ許す (CC-FED-T1、transport-policy.ts)。
 * 戻り値は正規化済み接続 URL。
 */
export function resolveHqEndpoint(hqUrl: string): string {
  const error = hqUrlTransportError(hqUrl);
  if (error) throw new Error(`federation HQ URL rejected: ${error}`);
  const url = new URL(hqUrl);
  if (!url.pathname || url.pathname === "/") url.pathname = "/federation/ws";
  return url.toString();
}

export function startFederationSiteClient(deps: FederationSiteClientDeps): FederationSiteClientHandle {
  const endpoint = resolveHqEndpoint(deps.hqUrl);
  const configCachePath = deps.configCachePath ?? defaultFederationConfigCachePath();
  let config = readFederationConfigCache(configCachePath);
  if (config) deps.onConfig?.(config);
  let configWrites: Promise<void> = Promise.resolve();
  let stopped = false;
  let linked = false;
  let backoffMs = BACKOFF_INITIAL_MS;
  let ws: WebSocket | null = null;
  let retryTimer: NodeJS.Timeout | null = null;
  let idleTimer: NodeJS.Timeout | null = null;
  const pendingEgress = new Map<string, { resolve: (result: FederationEgressResultFrame) => void; timer: NodeJS.Timeout }>();
  /** hello に載せる持ち主の写し。 空なら載せない (古い拠点と同じに見え、 本社は指令を渡さない)。 */
  const ownerIdsField = (): { owner_ids?: readonly FederationActor[] } => {
    const ownerIds = deps.ownerIds?.() ?? [];
    return ownerIds.length > 0 ? { owner_ids: ownerIds } : {};
  };

  const pendingMirror = new Map<string, { resolve: (result: FederationMirrorOpenResultFrame) => void; timer: NodeJS.Timeout }>();
  const mirrorFailure = (requestId: string, error: string): FederationMirrorOpenResultFrame =>
    ({ v: FEDERATION_PROTOCOL_VERSION, type: "mirror-open-result", request_id: requestId, ok: false, error });

  const rejectPendingEgress = (error: string): void => {
    for (const [requestId, pending] of pendingEgress) {
      clearTimeout(pending.timer);
      pending.resolve({ v: FEDERATION_PROTOCOL_VERSION, type: "egress-result", request_id: requestId, ok: false, error });
    }
    pendingEgress.clear();
    for (const [requestId, pending] of pendingMirror) {
      clearTimeout(pending.timer);
      pending.resolve(mirrorFailure(requestId, error));
    }
    pendingMirror.clear();
  };

  const scheduleReconnect = () => {
    if (stopped) return;
    retryTimer = setTimeout(connect, backoffMs);
    retryTimer.unref?.();
    backoffMs = Math.min(backoffMs * 2, BACKOFF_MAX_MS);
  };

  const connect = () => {
    if (stopped) return;
    // ハンドラは必ずこの socket を見る。再接続後に古い socket のハンドラが遅れて
    // 発火しても、外側の可変 ws (= 新しい接続) へ ack を撃たないようにするため。
    const socket = new WebSocket(endpoint);
    ws = socket;

    let lastActivityMs = Date.now();
    const markActive = () => { lastActivityMs = Date.now(); };
    if (idleTimer) clearInterval(idleTimer);
    idleTimer = setInterval(() => {
      if (Date.now() - lastActivityMs <= HQ_IDLE_TIMEOUT_MS) return;
      log.warn({ idleMs: Date.now() - lastActivityMs }, "federation link idle; terminating to reconnect");
      // terminate は close を発火させるので、再接続は既存の close ハンドラに任せる。
      try { socket.terminate(); } catch { /* already dead */ }
    }, HQ_IDLE_CHECK_MS);
    idleTimer.unref?.();

    socket.on("open", () => {
      markActive();
      socket.send(serializeFederationFrame({
        type: "hello",
        site_id: deps.siteId,
        token: deps.token,
        site_version: deps.siteVersion,
        ...(deps.platform ? { platform: deps.platform } : {}),
        ...ownerIdsField(),
      }));
    });
    socket.on("ping", markActive);
    socket.on("pong", markActive);

    socket.on("message", (raw) => {
      markActive();
      const parsed = parseFederationFrame(raw.toString());
      if (!parsed.ok) {
        log.warn({ reason: parsed.reason, detail: parsed.detail }, "federation frame rejected (from hq)");
        return;
      }
      const frame = parsed.frame;
      if (frame.type === "welcome") {
        linked = true;
        backoffMs = BACKOFF_INITIAL_MS;
        log.info({ hqVersion: frame.hq_version, pending: frame.pending_events, v: FEDERATION_PROTOCOL_VERSION }, "federation link established");
        deps.onLinked?.({ hqVersion: frame.hq_version, pendingEvents: frame.pending_events });
        return;
      }
      if (frame.type === "event") {
        try {
          deps.onEvent?.(frame.payload, frame.seq);
        } catch (e) {
          log.warn({ err: (e as Error).message, seq: frame.seq }, "federation onEvent handler failed");
        }
        if (socket.readyState === WebSocket.OPEN) {
          socket.send(serializeFederationFrame({ type: "ack", seq: frame.seq }));
        }
        return;
      }
      if (frame.type === "config-snapshot" || frame.type === "config-update") {
        // link 後は本社の値が唯一の正本。古いオフラインキャッシュを必ず置き換える。
        const snapshot = frame.snapshot;
        config = snapshot;
        // The cache write is async; chain it so snapshots persist and reach onConfig in arrival order.
        configWrites = configWrites.then(async () => {
          try {
            await writeFederationConfigCache(configCachePath, snapshot);
          } catch (e) {
            log.warn({ err: (e as Error).message }, "federation config cache write failed");
          }
          deps.onConfig?.(snapshot);
        }).catch((e) => log.warn({ err: (e as Error).message }, "federation onConfig handler failed"));
        return;
      }
      if (frame.type === "egress-result") {
        const pending = pendingEgress.get(frame.request_id);
        if (!pending) return;
        pendingEgress.delete(frame.request_id);
        clearTimeout(pending.timer);
        pending.resolve(frame);
        return;
      }
      if (frame.type === "mirror-open-result") {
        const pending = pendingMirror.get(frame.request_id);
        if (!pending) return;
        pendingMirror.delete(frame.request_id);
        clearTimeout(pending.timer);
        pending.resolve(frame);
        return;
      }
      if (frame.type === "inquiry-request" || frame.type === "inquiry-result") {
        try {
          if (frame.type === "inquiry-request") deps.onInquiryRequest?.(frame);
          else deps.onInquiryResult?.(frame);
        } catch (e) {
          log.warn({ err: (e as Error).message, type: frame.type }, "federation inquiry handler failed");
        }
        return;
      }
      if (frame.type === "proposal-offer") {
        try {
          deps.onProposalOffer?.(frame);
        } catch (e) {
          log.warn({ err: (e as Error).message, hqProposalId: frame.hq_proposal_id }, "federation proposal offer handler failed");
        }
        return;
      }
      if (frame.type === "error") {
        log.warn({ code: frame.code, message: frame.message }, "federation error from hq");
        // 失効 / 認証失敗は再接続しても直らない — 停止して人間の再設定を待つ。
        // 黙って連合リンクを畳むと気付けないので、エラーチャンネルにも上げる。
        if (frame.code === "revoked" || frame.code === "auth_failed") {
          stopped = true;
          reportError(
            "federation",
            `連合リンクを停止しました (${frame.code})。本社でのトークン再発行と CONCORDIA_FEDERATION_SITE_TOKEN の再設定が必要です`,
            { site_id: deps.siteId, code: frame.code },
          );
        }
        return;
      }
      log.warn({ type: frame.type }, "federation frame ignored (not expected from hq)");
    });

    socket.on("close", () => {
      // 置き換え済みの古い socket の後始末で、新しい接続の watchdog を止めない。
      if (ws === socket && idleTimer) {
        clearInterval(idleTimer);
        idleTimer = null;
      }
      if (ws !== socket) return;
      linked = false;
      rejectPendingEgress("HQ link closed before egress completed");
      deps.onUnlinked?.();
      if (stopped) return;
      log.info({ backoffMs }, "federation link closed; reconnecting");
      scheduleReconnect();
    });

    socket.on("error", (e) => {
      log.warn({ err: (e as Error).message }, "federation link error");
      // close が続けて発火するので再接続は close 側で行う。
    });
  };

  connect();

  return {
    stop() {
      stopped = true;
      if (retryTimer) clearTimeout(retryTimer);
      if (idleTimer) { clearInterval(idleTimer); idleTimer = null; }
      try { ws?.close(1000, "site shutting down"); } catch { /* ignore */ }
      rejectPendingEgress("site client stopped");
    },
    isLinked() {
      return linked;
    },
    send(frame) {
      if (!linked || !ws || ws.readyState !== WebSocket.OPEN) return false;
      try {
        ws.send(serializeFederationFrame(frame));
        return true;
      } catch (e) {
        log.warn({ err: (e as Error).message, type: frame.type }, "federation direct frame send failed (to hq)");
        return false;
      }
    },
    getConfig() {
      return config;
    },
    requestEgress(input) {
      const requestId = input.requestId ?? randomUUID();
      // 同じ id を二重に走らせると、先行分の timer が後発分の pending を消して
      // どちらか一方が永久に resolve しない。呼び出し側の id 衝突はここで断る。
      if (pendingEgress.has(requestId)) {
        return Promise.resolve({ v: FEDERATION_PROTOCOL_VERSION, type: "egress-result", request_id: requestId, ok: false, error: "an egress request with this id is already in flight" });
      }
      if (!linked || !ws || ws.readyState !== WebSocket.OPEN) {
        return Promise.resolve({ v: FEDERATION_PROTOCOL_VERSION, type: "egress-result", request_id: requestId, ok: false, error: "HQ link is not connected" });
      }
      return new Promise((resolve) => {
        const timer = setTimeout(() => {
          pendingEgress.delete(requestId);
          resolve({ v: FEDERATION_PROTOCOL_VERSION, type: "egress-result", request_id: requestId, ok: false, error: "egress request timed out after 30 seconds" });
        }, EGRESS_TIMEOUT_MS);
        timer.unref?.();
        pendingEgress.set(requestId, { resolve, timer });
        try {
          ws!.send(serializeFederationFrame({
            type: "egress-request",
            request_id: requestId,
            guild_id: input.guildId,
            channel_id: input.channelId,
            text: input.text,
            ...(input.username ? { username: input.username } : {}),
            ...(input.avatarUrl ? { avatar_url: input.avatarUrl } : {}),
            ...(input.mentionRequester ? { mention_requester: true } : {}),
            ...(input.question ? { question: input.question } : {}),
            ...(input.ackMessageId ? { ack_message_id: input.ackMessageId } : {}),
          }));
        } catch (e) {
          pendingEgress.delete(requestId);
          clearTimeout(timer);
          resolve({ v: FEDERATION_PROTOCOL_VERSION, type: "egress-result", request_id: requestId, ok: false, error: (e as Error).message });
        }
      });
    },
    requestMirrorOpen(input) {
      const requestId = randomUUID();
      if (!linked || !ws || ws.readyState !== WebSocket.OPEN) {
        return Promise.resolve(mirrorFailure(requestId, "HQ link is not connected"));
      }
      return new Promise((resolve) => {
        const timer = setTimeout(() => {
          pendingMirror.delete(requestId);
          resolve(mirrorFailure(requestId, "mirror request timed out after 30 seconds"));
        }, EGRESS_TIMEOUT_MS);
        timer.unref?.();
        pendingMirror.set(requestId, { resolve, timer });
        try {
          ws!.send(serializeFederationFrame({ type: "mirror-open-request", request_id: requestId, session_id: input.sessionId, title: input.title, text: input.text }));
        } catch (e) {
          pendingMirror.delete(requestId);
          clearTimeout(timer);
          resolve(mirrorFailure(requestId, (e as Error).message));
        }
      });
    },
  };
}
