/**
 * 連合 listener (本社側)。
 *
 * 信頼境界 (spec/plan/multi-site-federation.md Phase 0):
 * - 既存の /v1 HTTP サーバ (loopback 信頼境界) とは別の node:http サーバ +
 *   別ポートで立てる。既定 OFF の opt-in (bootstrap/core.ts が env を見て起動)。
 * - この面で受け付ける操作は protocol.ts で定義したフレームだけ。/v1 への
 *   透過転送経路は作らない (HTTP リクエストは全て 404)。
 * - TLS は前段のトンネル / 逆プロキシで終端する。
 *
 * 接続フロー: hello (期限内・先頭フレーム) → トークン照合 (定数時間) →
 * welcome → outbox 配送 (seq 昇順) → ack で削除。死活は WS ping/pong。
 */

import { createServer, type Server as HttpServer } from "node:http";
import { WebSocketServer, WebSocket } from "ws";
import { eventBus } from "../events.js";
import { reportError } from "../errors.js";
import { createChildLogger } from "../shared/logger.js";
import type { FederationSitesRepo } from "../db/federation-sites-repo.js";
import type { FederationOutboxRepo } from "../db/federation-outbox-repo.js";
import type { FederationPreservationKind, FederationPreservationRepo } from "../db/federation-preservation-repo.js";
import type { FederationConnections } from "./hq-connections.js";
import {
  parseFederationFrame,
  serializeFederationFrame,
  type FederationErrorCode,
} from "./protocol.js";
import type { FederationConfigSnapshot } from "./protocol.js";
import type {
  FederationActivityReportFrame,
  FederationEgressRequestFrame,
  FederationFrameInput,
  FederationInquiryRequestFrame,
  FederationInquiryResultFrame,
  FederationMirrorOpenRequestFrame,
  FederationProposalStatusFrame,
} from "./protocol.js";
import { isAllowedFederationRemote } from "./transport-policy.js";
import type { FederationActor } from "./site-actor.js";
import { createRetiredFrameNotice, isRetiredFrameType } from "./retired-frame-notice.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:3504b368 */
import augurContract_85c790ae from './hq-listener-shutdown.contract.js'; /* augur-inject:contract-predicate:246c45a0 */

const log = createChildLogger("federation/hq");

const HELLO_TIMEOUT_MS = 10_000;
const PING_INTERVAL_MS = 25_000;
const DELIVERY_BATCH = 100;
/** 認証失敗レート制限: 窓内の失敗がこの回数を超えた remote は hello を見ずに切る。 */
const AUTH_FAILURE_LIMIT = 5;
const AUTH_FAILURE_WINDOW_MS = 60_000;
/**
 * フレーム全体の上限。この面は (トンネル経由で) 外部公開されうるので、
 * ws 既定の 100MB は許さない。認証後は egress-request が本文 (protocol.ts で
 * 8,000 文字上限) を運ぶので、UTF-8 で 3 バイト級の文字が並んでも収まる幅を取る。
 * ws の maxPayload 超過は接続ごと 1009 で落とすため、ここを本文上限より狭くすると
 * 長文 1 通で連合リンクが切れて再接続ループに入る。
 */
const MAX_FRAME_BYTES = 64 * 1024;
/**
 * 認証前フレームの上限。hello は site_id + token + version だけなので 8KB で十分。
 * 未認証の相手に 64KB を許さないための、ハンドシェイク中だけの追加の絞り。
 */
const MAX_PRE_AUTH_FRAME_BYTES = 8 * 1024;
/**
 * hello 待ち (未認証) 接続の同時数上限。認証失敗を伴わない接続だけを大量に開くと
 * レート制限に記録が残らないため、ここで別に頭を押さえる。
 *
 * 全体上限だけだと、1 つの攻撃元が hello を送らない接続を上限まで張り続けるだけで
 * 全拠点の再接続を締め出せる (hello 待ちは 10 秒 = 張り替えれば恒久的に占有できる)。
 * remote 単位の上限を併せて課し、締め出しを発信元の中に閉じ込める。
 */
const MAX_PENDING_HANDSHAKES = 64;
const MAX_PENDING_HANDSHAKES_PER_REMOTE = 4;

export interface FederationListenerDeps {
  host: string;
  port: number;
  sites: FederationSitesRepo;
  outbox: FederationOutboxRepo;
  /**
   * 受領台帳 (migration 192)。注入すると egress / mirror-open は同じ
   * (site_id, kind, request_id) を 1 回だけ実行し、再送には保存した結果を
   * 返す。実行中に落ちた依頼は再実行せず結果不明として返す。
   */
  receipts?: FederationPreservationRepo;
  connections: FederationConnections;
  /** welcome で名乗る本社バージョン (package.json version 等)。 */
  hqVersion: string;
  nowSec?: () => number;
  /** 設定の正本は HQ だけにあり、接続ごとに現在値を組み立てて送る。 */
  createConfigSnapshot?: (siteId: string) => FederationConfigSnapshot | Promise<FederationConfigSnapshot>;
  /** Discord 実体は bootstrap から注入する。federation は chat 層を知らない。 */
  handleEgressRequest?: (siteId: string, request: FederationEgressRequestFrame) => Promise<{ ok: boolean; error?: string }>;
  /** 拠点からのワンショット調査依頼 / 結果 (SPEC-FED-INQUIRY)。 振り分けは runtime が持つ。 */
  handleInquiryRequest?: (siteId: string, request: FederationInquiryRequestFrame) => void;
  handleInquiryResult?: (siteId: string, result: FederationInquiryResultFrame) => void;
  /** 拠点で起動したセッションを本社の Session フォーラムへ映す投稿を立てる (SPEC-FED-SITE-SESSION-MIRROR)。 */
  handleMirrorOpen?: (siteId: string, request: FederationMirrorOpenRequestFrame) => Promise<{ ok: boolean; guildId?: string; channelId?: string; error?: string }>;
  /** 拠点のその日の作業記録を受け取る (SPEC-FED-SITE-ACTIVITY)。 応答は返さない。 */
  handleActivityReport?: (siteId: string, report: FederationActivityReportFrame) => void;
  /** 拠点から実装カードの提案状態返送を受け取る (段 8、CC-UL-INV-19/20)。 */
  handleProposalStatus?: (siteId: string, status: FederationProposalStatusFrame) => void;
  /**
   * 認証済みの hello で拠点が名乗った持ち主の写し (SPEC-FED-OWNER-CHECK)。 名乗りが無い (古い拠点) ときは null。
   * 本社は拠点への起動・注入・回答の前にこれと操作者を照合する。
   */
  recordSiteOwners?: (siteId: string, owners: readonly FederationActor[] | null) => void;
  /**
   * 接続元を受け付けるか (CC-FED-T2)。既定は loopback / tailnet だけ (transport-policy.ts)。
   * env CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE=1 のとき runtime が「全て許可」を渡す。
   */
  isAllowedRemote?: (remoteAddress: string | undefined) => boolean;
}

export interface FederationListenerHandle {
  port: number;
  /** 接続中なら即時配送、切断中は outbox 保持。dropped>0 はエラーチャンネルへ通知済み。 */
  enqueue(siteId: string, payload: unknown): Promise<{ seq: number; dropped: number }>;
  /** 拠点の live 接続を明示的に切る (revoke 時など)。 */
  disconnect(siteId: string, code: FederationErrorCode): void;
  /** 明示的な再配布は link 中の site へだけ update として送る。 */
  sendConfigUpdate(siteId: string): Promise<boolean>;
  send(siteId: string, frame: FederationFrameInput): boolean;
  close(): void;
}

interface LiveSocket {
  ws: WebSocket;
  lastSentSeq: number;
  isAlive: boolean;
}

export function acceptsFederationFrames(closing: boolean, readyState: number): boolean {
  return !closing && readyState === WebSocket.OPEN;
}
// @ts-expect-error augur-inject
acceptsFederationFrames = contract(acceptsFederationFrames, { ...augurContract_85c790ae, contractId: 'federation-shutdown-C-101', mode: 'observe', sample: 1, where: 'src/federation/hq-listener.ts:111', rule: 'contract-wrap', id: '85c790ae' }); /* augur-inject:contract-wrap:85c790ae */

export function startFederationListener(deps: FederationListenerDeps): Promise<FederationListenerHandle> {
  const nowSec = deps.nowSec ?? (() => Math.floor(Date.now() / 1000));
  const isAllowedRemote = deps.isAllowedRemote ?? isAllowedFederationRemote;
  const sockets = new Map<string, LiveSocket>();
  const authFailures = new Map<string, { count: number; windowStartMs: number }>();
  /** hello 待ちの接続数 (MAX_PENDING_HANDSHAKES の分母)。 */
  let pendingHandshakes = 0;
  /** remote 別の hello 待ち接続数。 0 になったら消す (エントリを溜めない)。 */
  const pendingByRemote = new Map<string, number>();
  let closing = false;

  // 連合面は WS 専用。HTTP リクエストへは何も生やさない (/v1 透過転送の禁止)。
  const server: HttpServer = createServer((_req, res) => {
    res.writeHead(404, { "content-type": "application/json" });
    res.end(JSON.stringify({ error: "federation endpoint is WebSocket only" }));
  });
  const wss = new WebSocketServer({ server, path: "/federation/ws", maxPayload: MAX_FRAME_BYTES });
  wss.on("error", (err) => log.error({ err: (err as Error).message }, "federation wss error"));

  function sendError(ws: WebSocket, code: FederationErrorCode, message: string): void {
    try {
      ws.send(serializeFederationFrame({ type: "error", code, message }));
    } catch { /* closing anyway */ }
  }

  function recordAuthFailure(remote: string): void {
    const now = Date.now();
    const entry = authFailures.get(remote);
    if (!entry || now - entry.windowStartMs > AUTH_FAILURE_WINDOW_MS) {
      authFailures.set(remote, { count: 1, windowStartMs: now });
      return;
    }
    entry.count += 1;
  }

  function isRateLimited(remote: string): boolean {
    const entry = authFailures.get(remote);
    if (!entry) return false;
    if (Date.now() - entry.windowStartMs > AUTH_FAILURE_WINDOW_MS) return false;
    return entry.count >= AUTH_FAILURE_LIMIT;
  }

  /** 拠点ごとに配送を 1 本にする (outbox を待つ間に重ねて呼ばれても、 同じ行を 2 度送らない)。 */
  const delivering = new Map<string, { again: boolean }>();
  function deliverPending(siteId: string): void {
    const running = delivering.get(siteId);
    if (running) {
      running.again = true;
      return;
    }
    const state = { again: false };
    delivering.set(siteId, state);
    void (async () => {
      do {
        state.again = false;
        await deliverPendingOnce(siteId);
      } while (state.again);
    })()
      .catch((e) => log.warn({ siteId, err: (e as Error).message }, "federation event delivery failed"))
      .finally(() => { delivering.delete(siteId); });
  }

  async function deliverPendingOnce(siteId: string): Promise<void> {
    const socket = sockets.get(siteId);
    if (!socket || socket.ws.readyState !== WebSocket.OPEN) return;
    const rows = await deps.outbox.listPending(siteId, socket.lastSentSeq, DELIVERY_BATCH);
    // 待つ間に接続が置き換わっていたら、 この接続の続きは送らない。
    if (sockets.get(siteId) !== socket || socket.ws.readyState !== WebSocket.OPEN) return;
    for (const row of rows) {
      let payload: unknown = null;
      try { payload = JSON.parse(row.payload); } catch { /* keep null */ }
      try {
        socket.ws.send(serializeFederationFrame({ type: "event", seq: row.seq, payload }));
        socket.lastSentSeq = row.seq;
      } catch (e) {
        log.warn({ siteId, err: (e as Error).message }, "federation event send failed");
        return;
      }
    }
  }

  function send(siteId: string, frame: FederationFrameInput): boolean {
    const socket = sockets.get(siteId);
    if (!socket || socket.ws.readyState !== WebSocket.OPEN) return false;
    try {
      socket.ws.send(serializeFederationFrame(frame));
      return true;
    } catch (e) {
      log.warn({ siteId, err: (e as Error).message }, "federation direct frame send failed");
      return false;
    }
  }

  /**
   * 依頼を台帳で 1 回だけ実行する。台帳が無ければ従来どおりそのまま実行。
   * 結果不明 (executing のまま) と中身違い (conflict) は実行せず、その旨を
   * 結果として返す。台帳自体が使えないときも実行しない (二重投稿より止める)。
   */
  async function executeOnce<T extends { ok: boolean; error?: string }>(
    siteId: string,
    kind: FederationPreservationKind,
    requestId: string,
    identityPayload: unknown,
    execute: () => Promise<T>,
    unavailable: T,
  ): Promise<T> {
    if (!deps.receipts) return execute();
    let claim;
    try {
      claim = await deps.receipts.claimReceipt(siteId, kind, requestId, identityPayload);
    } catch (e) {
      log.warn({ siteId, kind, err: (e as Error).message }, "federation receipt claim failed; not executing");
      return { ...unavailable, error: "HQ receipt ledger is unavailable; request not executed" };
    }
    if (claim.kind === "completed") {
      try { return JSON.parse(claim.result) as T; } catch { /* fall through to unknown */ }
      return { ...unavailable, error: "stored receipt result is unreadable; request not re-executed" };
    }
    if (claim.kind === "unknown") {
      log.warn({ siteId, kind, requestId }, "federation request outcome unknown; not re-executing");
      return { ...unavailable, error: "outcome unknown: a previous attempt may have executed; not re-executed (see HQ receipt ledger)" };
    }
    if (claim.kind === "conflict") {
      log.warn({ siteId, kind, requestId }, "federation request id reused with different payload; not executing");
      return { ...unavailable, error: "request_id was already used with a different payload; not executed" };
    }
    const result = await execute();
    try {
      await deps.receipts.completeReceipt(siteId, kind, requestId, result);
    } catch (e) {
      // 結果を保存できないと再送時に結果不明になる。再実行はしないので
      // 二重投稿にはならないが、拠点へは今回の結果をそのまま返す。
      log.warn({ siteId, kind, err: (e as Error).message }, "federation receipt complete failed");
    }
    return result;
  }

  wss.on("connection", (ws, req) => {
    const remote = req.socket.remoteAddress ?? "unknown";
    let siteId: string | null = null;
    // 廃止フレームの「拠点の更新が必要」通知は 1 接続 1 回 (拠点 ID × 種別ごと)。
    const retiredFrameNotice = createRetiredFrameNotice();
    ws.on("error", (err) => log.warn({ remote, siteId, err: (err as Error).message }, "federation socket error"));

    if (closing) {
      ws.close(1001, "hq shutting down");
      return;
    }
    // CC-FED-T2: 平文 ws を許すのは tailnet (WireGuard) の内側だけなので、それ以外の接続元は hello 前に切る。
    if (!isAllowedRemote(req.socket.remoteAddress)) {
      log.warn({ remote }, "federation connection rejected: remote is not loopback or tailnet");
      ws.close(1008, "remote not allowed");
      return;
    }
    if (isRateLimited(remote)) {
      log.warn({ remote }, "federation connection rejected: auth failure rate limit");
      ws.close(1008, "rate limited");
      return;
    }

    const remotePending = pendingByRemote.get(remote) ?? 0;
    if (pendingHandshakes >= MAX_PENDING_HANDSHAKES || remotePending >= MAX_PENDING_HANDSHAKES_PER_REMOTE) {
      log.warn(
        { remote, pending: pendingHandshakes, remotePending },
        "federation connection rejected: too many pending handshakes",
      );
      ws.close(1013, "try again later");
      return;
    }
    pendingHandshakes += 1;
    pendingByRemote.set(remote, remotePending + 1);
    let handshakePending = true;
    /** hello 待ちを抜けた (認証成功 or 切断) ときに一度だけ数を戻す。 */
    const settleHandshake = (): void => {
      if (!handshakePending) return;
      handshakePending = false;
      pendingHandshakes -= 1;
      const left = (pendingByRemote.get(remote) ?? 1) - 1;
      if (left > 0) pendingByRemote.set(remote, left);
      else pendingByRemote.delete(remote);
    };

    const helloTimer = setTimeout(() => {
      if (!siteId && acceptsFederationFrames(closing, ws.readyState)) {
        sendError(ws, "auth_failed", "hello timeout");
        ws.close(1008, "hello timeout");
      }
    }, HELLO_TIMEOUT_MS);
    helloTimer.unref?.();

    /** 死活の更新は待たない (失敗は記録だけ)。 */
    const touchSeen = (id: string): void => {
      void deps.sites.touchSeen(id).catch((e) => log.warn({ siteId: id, err: (e as Error).message }, "federation site touch failed"));
    };
    // 1 接続のフレームは届いた順に 1 件ずつ処理する (hello の照合を待つ間に次のフレームを先に処理しない)。
    let frames: Promise<void> = Promise.resolve();
    ws.on("message", (raw) => {
      frames = frames.then(() => handleFrame(raw)).catch((e) => {
        log.warn({ remote, siteId, err: (e as Error).message }, "federation frame handling failed");
      });
    });

    const handleFrame = async (raw: import("ws").RawData): Promise<void> => {
      if (!acceptsFederationFrames(closing, ws.readyState)) return;
      const text = raw.toString();
      if (!siteId && Buffer.byteLength(text) > MAX_PRE_AUTH_FRAME_BYTES) {
        log.warn({ remote }, "federation frame rejected: too large before hello");
        recordAuthFailure(remote);
        sendError(ws, "invalid_frame", "frame too large before hello");
        ws.close(1008, "frame too large");
        return;
      }
      const parsed = parseFederationFrame(text);
      if (!parsed.ok) {
        // 監査ログ: 何を拒否したか (値そのものは出さない)。
        log.warn({ remote, siteId, reason: parsed.reason, detail: parsed.detail }, "federation frame rejected");
        if (!siteId) {
          recordAuthFailure(remote);
          sendError(ws, parsed.reason === "unsupported_version" ? "unsupported_version" : "invalid_frame", parsed.reason);
          ws.close(1008, parsed.reason);
        }
        return;
      }
      const frame = parsed.frame;

      if (!siteId) {
        // 認証前は hello 以外を受け付けない。
        if (frame.type !== "hello") {
          recordAuthFailure(remote);
          sendError(ws, "auth_failed", "hello required first");
          ws.close(1008, "hello required");
          return;
        }
        const verified = await deps.sites.verifyToken(frame.site_id, frame.token);
        // 照合を待つ間に閉じた・止めた接続は進めない。
        if (!acceptsFederationFrames(closing, ws.readyState)) return;
        if (!verified) {
          recordAuthFailure(remote);
          log.warn({ remote, siteId: frame.site_id }, "federation auth failed");
          sendError(ws, "auth_failed", "invalid site credentials");
          ws.close(1008, "auth failed");
          return;
        }
        clearTimeout(helloTimer);
        settleHandshake();
        // 正しいトークンを出せた remote の失敗記録は捨てる。残したままだと、
        // 起動直後に数回失敗した拠点が (成功後の再接続で) 窓が閉じるまで弾かれる。
        authFailures.delete(remote);
        siteId = frame.site_id;
        const siteVersion = frame.site_version ?? null;
        const platform = frame.platform ?? null;

        // 同一拠点の旧接続は置き換える (拠点プロセス再起動後の残骸対策)。
        const existing = sockets.get(siteId);
        if (existing) {
          sendError(existing.ws, "replaced", "a newer connection for this site was established");
          try { existing.ws.close(1000, "replaced"); } catch { /* already closing */ }
        }

        sockets.set(siteId, { ws, lastSentSeq: 0, isAlive: true });
        const connectedSiteId = siteId;
        void deps.sites.touchConnected(siteId, siteVersion, platform)
          .catch((e) => log.warn({ siteId: connectedSiteId, err: (e as Error).message }, "federation site touch failed"));
        deps.recordSiteOwners?.(siteId, frame.owner_ids ?? null);
        deps.connections.attach({
          siteId,
          connectedAtSec: nowSec(),
          lastSeenSec: nowSec(),
          siteVersion,
          remoteAddress: remote,
        });
        eventBus.emit({ type: "federation.site.connected", site_id: siteId, ts: nowSec() });
        log.info({ siteId, remote }, "federation site connected");
        const pendingEvents = await deps.outbox.pendingCount(siteId);
        const snapshot = await createConfigSnapshot(siteId);
        if (!acceptsFederationFrames(closing, ws.readyState)) return;
        ws.send(serializeFederationFrame({
          type: "welcome",
          hq_version: deps.hqVersion,
          pending_events: pendingEvents,
        }));
        ws.send(serializeFederationFrame({
          type: "config-snapshot",
          snapshot,
        }));
        deliverPending(siteId);
        return;
      }

      if (frame.type === "egress-request") {
        void (async () => {
          const result = await executeOnce(
            siteId!, "egress", frame.request_id, frame,
            async () => deps.handleEgressRequest
              ? deps.handleEgressRequest(siteId!, frame)
              : { ok: false, error: "HQ egress is unavailable" },
            { ok: false },
          );
          send(siteId!, {
            type: "egress-result",
            request_id: frame.request_id,
            ok: result.ok,
            ...(result.error ? { error: result.error } : {}),
          });
        })().catch((e) => {
          log.warn({ siteId, err: (e as Error).message }, "federation egress request failed");
          send(siteId!, { type: "egress-result", request_id: frame.request_id, ok: false, error: "HQ egress failed" });
        });
        return;
      }

      if (frame.type === "mirror-open-request") {
        void (async () => {
          // mirror の同一性は session_id で決める (題名・本文が再依頼で変わっても
          // 同じ投稿を返し、二重に立てない)。
          const result = await executeOnce(
            siteId!, "mirror-open", frame.request_id, { session_id: frame.session_id },
            async (): Promise<{ ok: boolean; guildId?: string; channelId?: string; error?: string }> => deps.handleMirrorOpen
              ? deps.handleMirrorOpen(siteId!, frame)
              : { ok: false, error: "HQ session mirror is unavailable" },
            { ok: false },
          );
          send(siteId!, {
            type: "mirror-open-result",
            request_id: frame.request_id,
            ok: result.ok,
            ...(result.guildId ? { guild_id: result.guildId } : {}),
            ...(result.channelId ? { channel_id: result.channelId } : {}),
            ...(result.error ? { error: result.error } : {}),
          });
        })().catch((e) => {
          log.warn({ siteId, err: (e as Error).message }, "federation mirror open failed");
          send(siteId!, { type: "mirror-open-result", request_id: frame.request_id, ok: false, error: "HQ session mirror failed" });
        });
        return;
      }

      if (frame.type === "activity-report") {
        touchSeen(siteId);
        deps.connections.touch(siteId, nowSec());
        try {
          deps.handleActivityReport?.(siteId, frame);
        } catch (e) {
          log.warn({ siteId, err: (e as Error).message }, "federation activity report handling failed");
        }
        return;
      }

      if (frame.type === "proposal-status") {
        touchSeen(siteId);
        deps.connections.touch(siteId, nowSec());
        try {
          deps.handleProposalStatus?.(siteId, frame);
        } catch (e) {
          log.warn({ siteId, err: (e as Error).message }, "federation proposal status handling failed");
        }
        return;
      }

      if (isRetiredFrameType(frame.type)) {
        // 廃止フレーム (例: 旧拠点の個人契約の週間使用量 usage-report、 2026-12-06 C2)。 本文は parse 時点で落ちている。
        // 保存も転送もしない。 ログには拠点 ID と種別だけを 1 接続 1 回出し、 値は出さない。 死活の更新は他フレームと揃える。
        touchSeen(siteId);
        deps.connections.touch(siteId, nowSec());
        if (retiredFrameNotice.shouldNotify(siteId, frame.type)) {
          log.warn({ siteId, type: frame.type }, "federation retired frame received; the site needs to be updated");
        }
        return;
      }

      if (frame.type === "inquiry-request" || frame.type === "inquiry-result") {
        touchSeen(siteId);
        deps.connections.touch(siteId, nowSec());
        try {
          if (frame.type === "inquiry-request") {
            if (deps.handleInquiryRequest) deps.handleInquiryRequest(siteId, frame);
            else send(siteId, { type: "inquiry-result", request_id: frame.request_id, ok: false, error: "HQ inquiry is unavailable", executed_by: "hq" });
          } else {
            deps.handleInquiryResult?.(siteId, frame);
          }
        } catch (e) {
          log.warn({ siteId, type: frame.type, err: (e as Error).message }, "federation inquiry frame handling failed");
        }
        return;
      }

      if (frame.type === "ack") {
        // 送っていない seq を ack させない。そのまま信じると、認証済みの拠点が
        // (バグでも故意でも) 大きな seq を投げるだけで未配送分を outbox から
        // 消せてしまう (= 静かなイベント欠落)。再接続直後の古い ack も同様に
        // lastSentSeq=0 で無効化され、再送 → 再 ack で正しく収束する。
        const acked = sockets.get(siteId);
        const ackSeq = Math.min(frame.seq, acked?.lastSentSeq ?? 0);
        if (ackSeq > 0) await deps.outbox.ackUpTo(siteId, ackSeq);
        touchSeen(siteId);
        deps.connections.touch(siteId, nowSec());
        deliverPending(siteId);
        return;
      }
      // 認証後の hello / event / welcome 等は連合面で許可した操作ではない。
      log.warn({ siteId, type: frame.type }, "federation frame ignored (not allowed from site)");
    };

    ws.on("pong", () => {
      if (!siteId || !acceptsFederationFrames(closing, ws.readyState)) return;
      const socket = sockets.get(siteId);
      if (socket) socket.isAlive = true;
      touchSeen(siteId);
      deps.connections.touch(siteId, nowSec());
    });

    ws.on("close", () => {
      clearTimeout(helloTimer);
      settleHandshake();
      if (!siteId) return;
      const socket = sockets.get(siteId);
      // replace 済みの旧接続の close で新接続を消さない。
      if (socket && socket.ws === ws) {
        sockets.delete(siteId);
        deps.connections.detach(siteId);
        eventBus.emit({ type: "federation.site.disconnected", site_id: siteId, ts: nowSec() });
        log.info({ siteId }, "federation site disconnected");
      }
    });
  });

  const pingTimer = setInterval(() => {
    // 期限切れの認証失敗記録を捨てる。これをしないと remote アドレスごとに
    // エントリが残り続け、外部公開面で無制限にメモリが増える。
    const now = Date.now();
    for (const [remote, entry] of authFailures) {
      if (now - entry.windowStartMs > AUTH_FAILURE_WINDOW_MS) authFailures.delete(remote);
    }
    for (const [id, socket] of sockets) {
      if (!socket.isAlive) {
        log.warn({ siteId: id }, "federation site heartbeat lost; terminating");
        try { socket.ws.terminate(); } catch { /* already dead */ }
        continue;
      }
      socket.isAlive = false;
      try { socket.ws.ping(); } catch { /* close handler cleans up */ }
    }
  }, PING_INTERVAL_MS);
  pingTimer.unref?.();

  const handle: FederationListenerHandle = {
    port: deps.port,
    async enqueue(siteId, payload) {
      const result = await deps.outbox.enqueue(siteId, payload);
      if (result.dropped > 0) {
        reportError(
          "federation",
          `連合 outbox 上限で拠点 ${siteId} の古いイベントを ${result.dropped} 件破棄しました`,
          { site_id: siteId, dropped: result.dropped },
        );
      }
      deliverPending(siteId);
      return result;
    },
    disconnect(siteId, code) {
      const socket = sockets.get(siteId);
      if (!socket) return;
      sendError(socket.ws, code, `disconnected by hq: ${code}`);
      // close の完了を待たずにレジストリから外す。失効 (revoke) の直後に配送を
      // 止めたいのに、経路断で TCP が半開のままだと close が来ず、次の ping 周期
      // (25 秒) まで enqueue が失効済み拠点へ配送を続けてしまう。
      // close ハンドラは sockets を引けなくなるので、切断イベントはここで出す。
      sockets.delete(siteId);
      deps.connections.detach(siteId);
      eventBus.emit({ type: "federation.site.disconnected", site_id: siteId, ts: nowSec() });
      log.info({ siteId, code }, "federation site disconnected by hq");
      try { socket.ws.close(1000, code); } catch { /* already closing */ }
    },
    async sendConfigUpdate(siteId) {
      if (!sockets.get(siteId)) return false;
      const snapshot = await createConfigSnapshot(siteId);
      const socket = sockets.get(siteId);
      if (!socket || socket.ws.readyState !== WebSocket.OPEN) return false;
      try {
        socket.ws.send(serializeFederationFrame({
          type: "config-update",
          snapshot,
        }));
        return true;
      } catch (e) {
        log.warn({ siteId, err: (e as Error).message }, "federation config update send failed");
        return false;
      }
    },
    send,
    close() {
      if (closing) return;
      closing = true;
      clearInterval(pingTimer);
      // Include peers that are still waiting to send hello.
      for (const ws of wss.clients) {
        ws.close(1001, "hq shutting down");
      }
      wss.close();
      server.close();
    },
  };

  async function createConfigSnapshot(siteId: string): Promise<FederationConfigSnapshot> {
    return await deps.createConfigSnapshot?.(siteId) ?? { discord: {}, templates: [] };
  }

  return new Promise((resolve, reject) => {
    const onError = (error: Error) => {
      // bind 失敗時は呼び出し側に handle が渡らない = close() されない。
      // ここで自分の後始末をしないと ping timer と wss が残る。
      clearInterval(pingTimer);
      wss.close();
      server.close();
      reject(error);
    };
    server.once("error", onError);
    server.listen(deps.port, deps.host, () => {
      server.off("error", onError);
      const address = server.address();
      const boundPort = typeof address === "object" && address ? address.port : deps.port;
      log.info({ host: deps.host, port: boundPort }, "federation listener started");
      resolve({ ...handle, port: boundPort });
    });
  });
}
