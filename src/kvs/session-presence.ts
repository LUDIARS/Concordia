/**
 * セッションの presence (spec/feature/kvs-signals.md の SPEC-CC-KVS-PRESENCE)。
 *
 * Lictor の heartbeat・event・pending-tasks の poll は、 そのたびに sessions.last_seen_at を書いていた。 KVS を使うときは:
 * - 毎回、 KVS の `presence:session:<id>` に最後に見た時刻 (秒) を TTL 60 秒で置く。
 * - DB (last_seen_at) へは、 セッションごとに 60 秒に 1 回だけ書く (`presence:db:<id>` を NX で置けたプロセスだけが書く。
 *   プロセスをまたいで間引く)。 lost の判定 (既定 30 分) に比べて十分短い。
 * - sweeper は lost にする前に KVS の presence を見て、 判定の時刻より後に見ていれば lost にせず DB を書き直す。
 * - KVS が無い・落ちている: 毎回 DB に書く (今までどおり)。 sweeper は DB だけで判定する。
 *
 * 正しさ (セッションの状態) は DB が持つ。 KVS が消えても、 次の heartbeat で DB へ書くだけ。
 *
 * SRP: presence の書き込みを KVS と DB に振り分けることだけ。
 */
import type { ConcordiaKvs } from "./concordia-kvs.js";

/** KVS の presence の TTL。 */
export const SESSION_PRESENCE_TTL_MS = 60_000;
/** DB の last_seen_at へ書く間隔 (セッションごと)。 */
export const SESSION_PRESENCE_DB_INTERVAL_MS = 60_000;

/** sessions-repo.ts の updateHeartbeat が問い合わせる口。 */
export interface HeartbeatThinning {
  /** presence を記録し、 DB の last_seen_at も書くべきかを返す。 */
  beat(sessionId: string, tsSec: number): Promise<boolean>;
}

/** sweeper が lost にする前に問い合わせる口。 */
export interface PresenceReader {
  /** KVS に残っている最後に見た時刻 (秒)。 無い・読めなければ null。 */
  lastSeen(sessionId: string): Promise<number | null>;
}

export class KvsSessionPresence implements HeartbeatThinning, PresenceReader {
  constructor(private readonly kvs: ConcordiaKvs) {}

  async beat(sessionId: string, tsSec: number): Promise<boolean> {
    if (!this.kvs.enabled) return true;
    const value = String(Math.floor(tsSec));
    const recorded = await this.kvs.call(
      "presence:beat",
      (port) => port.setString("sessionPresence", sessionId, value, { ttlMs: SESSION_PRESENCE_TTL_MS }),
      false,
    );
    // KVS に置けなかったら (落ちている・形の合わない id)、 今までどおり DB に書く。
    if (!recorded) return true;
    return this.kvs.call(
      "presence:db-mark",
      (port) => port.setString("sessionPresenceDbMark", sessionId, "1", { ttlMs: SESSION_PRESENCE_DB_INTERVAL_MS, onlyIfAbsent: true }),
      true,
    );
  }

  async lastSeen(sessionId: string): Promise<number | null> {
    if (!this.kvs.enabled) return null;
    const raw = await this.kvs.call("presence:read", (port) => port.getString("sessionPresence", sessionId), null);
    return raw === null ? null : Number(raw);
  }
}
