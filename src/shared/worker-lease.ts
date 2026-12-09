import { randomUUID } from "node:crypto";

/**
 * lease の置き場 (discord_config)。 `get` は表の写し (別のプロセスの書き込みは数秒遅れて見える) で、
 * 生きている lease の有無を見るだけに使う。 取るときと更新は `read` と `compareAndSwap` で DB を見る。
 */
export interface WorkerLeaseRepo {
  get(key: string): string | null;
  read(key: string): Promise<string | null>;
  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean>;
}

export interface WorkerLease {
  kind: "worker";
  role: string;
  owner: string;
  pid: number;
  ts: number;
  expires_at: number;
  fencing_token: number;
}

export const WORKER_LEASE_TTL_MS = 90_000;
export const WORKER_HEARTBEAT_MS = 30_000;
export const WORKER_LEASE_CHECK_MS = 15_000;

export type WorkerLeaseLossReason = "replaced" | "expired";

export interface WorkerLeaseHandle {
  readonly lease: WorkerLease;
  owns(): boolean;
  /** Resolves only when ownership is lost unexpectedly. An intentional stop does not resolve it. */
  readonly lost: Promise<WorkerLeaseLossReason>;
  /** 止めて行を手放す。 手放しの書き込みが終わったら resolve する (失敗しても reject しない。 TTL で切れる)。 */
  stop(): Promise<void>;
}

export function readWorkerLease(
  repo: Pick<WorkerLeaseRepo, "get">,
  opts: {
    key: string;
    role: string;
    now?: number;
    ttlMs?: number;
  },
): WorkerLease | null {
  return parseWorkerLease(repo.get(opts.key), opts);
}

function parseWorkerLease(
  raw: string | null,
  opts: { role: string; now?: number; ttlMs?: number },
): WorkerLease | null {
  if (!raw) return null;
  try {
    const o = JSON.parse(raw) as Partial<WorkerLease>;
    const roleOk = o.role === opts.role;
    const now = opts.now ?? Date.now();
    const ttlMs = opts.ttlMs ?? WORKER_LEASE_TTL_MS;
    if (
      o.kind === "worker" &&
      roleOk &&
      typeof o.owner === "string" && o.owner.length > 0 &&
      typeof o.pid === "number" &&
      typeof o.ts === "number" &&
      typeof o.expires_at === "number" &&
      typeof o.fencing_token === "number" && Number.isInteger(o.fencing_token) && o.fencing_token > 0 &&
      o.expires_at > now && now - o.ts < ttlMs
    ) {
      return {
        kind: "worker", role: opts.role, owner: o.owner, pid: o.pid, ts: o.ts,
        expires_at: o.expires_at, fencing_token: o.fencing_token,
      };
    }
  } catch {
    // Broken leases are ignored; the next heartbeat will replace them.
  }
  return null;
}

export async function startWorkerLease(
  repo: WorkerLeaseRepo,
  opts: {
    key: string;
    role: string;
    pid?: number;
    now?: () => number;
    heartbeatMs?: number;
    ttlMs?: number;
    owner?: string;
  },
): Promise<WorkerLeaseHandle> {
  const pid = opts.pid ?? process.pid;
  const now = opts.now ?? Date.now;
  const ttlMs = opts.ttlMs ?? WORKER_LEASE_TTL_MS;
  const owner = opts.owner ?? randomUUID();
  // 取るときは写しではなく DB を読む (別のプロセスが直前に取った lease を見落とさない)。
  const priorRaw = await repo.read(opts.key);
  const priorToken = parseFencingToken(priorRaw);
  const acquiredAt = now();
  let lease: WorkerLease = {
    kind: "worker",
    role: opts.role,
    owner,
    pid,
    ts: acquiredAt,
    expires_at: acquiredAt + ttlMs,
    fencing_token: priorToken + 1,
  };
  const active = parseWorkerLease(priorRaw, { role: opts.role, now: acquiredAt, ttlMs });
  if (active || !await repo.compareAndSwap(opts.key, priorRaw, JSON.stringify(lease))) {
    throw new Error(`worker lease already owned: ${opts.key}`);
  }
  let currentRaw = JSON.stringify(lease);
  let owned = true;
  let resolveLost: ((reason: WorkerLeaseLossReason) => void) | null = null;
  const lost = new Promise<WorkerLeaseLossReason>((resolve) => { resolveLost = resolve; });
  let expiryTimer: NodeJS.Timeout | null = null;

  const loseOwnership = (reason: WorkerLeaseLossReason): void => {
    if (!owned) return;
    owned = false;
    clearInterval(timer);
    if (expiryTimer) clearTimeout(expiryTimer);
    expiryTimer = null;
    resolveLost?.(reason);
    resolveLost = null;
  };
  const armExpiry = (): void => {
    if (expiryTimer) clearTimeout(expiryTimer);
    const remainingMs = Math.max(0, lease.expires_at - now());
    expiryTimer = setTimeout(() => loseOwnership("expired"), remainingMs);
    expiryTimer.unref?.();
  };
  let beating = false;
  const beat = async (): Promise<void> => {
    // 前の回が DB を待って終わっていなければ次の回を飛ばす。
    if (!owned || beating) return;
    beating = true;
    try {
      const ts = now();
      // Once our last confirmed lease has expired, renewing it would let an old worker
      // resume after a DB stall while a successor may already be taking ownership.
      if (ts >= lease.expires_at) {
        loseOwnership("expired");
        return;
      }
      const next = { ...lease, ts, expires_at: ts + ttlMs } satisfies WorkerLease;
      const nextRaw = JSON.stringify(next);
      if (!await repo.compareAndSwap(opts.key, currentRaw, nextRaw)) {
        loseOwnership("replaced");
        return;
      }
      lease = next;
      currentRaw = nextRaw;
      armExpiry();
    } catch {
      // A transient DB error may recover before the last confirmed expiry. The expiry
      // timer still fences this worker if heartbeats remain unavailable past the TTL.
    } finally {
      beating = false;
    }
  };
  const timer = setInterval(() => { void beat(); }, opts.heartbeatMs ?? WORKER_HEARTBEAT_MS);
  timer.unref?.();
  armExpiry();
  return {
    get lease() { return lease; },
    owns: () => owned && now() < lease.expires_at,
    lost,
    async stop() {
      clearInterval(timer);
      if (expiryTimer) clearTimeout(expiryTimer);
      expiryTimer = null;
      if (!owned) return;
      owned = false;
      // Best effort; the TTL will expire stale leases.
      await repo.compareAndSwap(opts.key, currentRaw, null).catch(() => undefined);
    },
  };
}

function parseFencingToken(raw: string | null): number {
  if (!raw) return 0;
  try {
    const value = (JSON.parse(raw) as { fencing_token?: unknown }).fencing_token;
    return typeof value === "number" && Number.isInteger(value) && value > 0 ? value : 0;
  } catch {
    return 0;
  }
}
