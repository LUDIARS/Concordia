import type { DbQueryable } from "../db/port/types.js";
import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import { queryOne } from "../db/port/db-port.js";
import { orderedRefresh, settledReady, startSnapshotRefresh } from "../db/port/ordered-snapshot.js";

export interface WatchTarget { platform: "slack" | "discord"; team: string; channel: string }
export function parseWatchTarget(input: string): WatchTarget | null {
  const discord = /^https:\/\/(?:www\.)?discord\.com\/channels\/(\d{17,20})\/(\d{17,20})\/?$/.exec(input.trim());
  if (discord) return { platform: "discord", team: discord[1], channel: discord[2] };
  const slack = /^(?:https:\/\/app\.slack\.com\/client\/)?(T[A-Z0-9]+)\/([CG][A-Z0-9]+)\/?$/.exec(input.trim());
  return slack ? { platform: "slack", team: slack[1], channel: slack[2] } : null;
}

/** 監視先の写しを読み直す既定の間隔。 */
export const WATCHED_CHANNELS_REFRESH_MS = 5_000;

const key = (platform: string, team: string, channel: string) => `${platform}\u0000${team}\u0000${channel}`;

/**
 * 記事の監視先と自動受付の設定 (spec/feature/slack-knowledge-flow.md KF-6・KF-10)。
 *
 * 1 つの口に 1 つ。 Slack・Discord の受信の振り分けは同期で決めるので、 `has`・`autoReceive` は表を読み直した写しから答える
 * (spec/design/db-port.md §9)。 写しは作ったときに読み (`ready`)、 自分の書き込みの後に読み直し、
 * 別のプロセス (core の API と Discord の bot) の書き込みは `startRefresh` の間隔で拾う。
 */
export function watchedChannels(db: DbQueryable): WatchedChannels {
  let snapshot = snapshots.get(db);
  if (!snapshot) {
    snapshot = createWatchedChannels(db);
    snapshots.set(db, snapshot);
  }
  return snapshot;
}

/** 1 つの口に写しは 1 つ (同じプロセスの API の書き込みが Discord・Slack の振り分けへすぐ効くように)。 */
const snapshots = new WeakMap<DbQueryable, WatchedChannels>();

function createWatchedChannels(db: DbQueryable) {
  const ensure = lazySchema(db, (d) => execStatements(d, [
    `CREATE TABLE IF NOT EXISTS knowledge_flow_channels(
    platform TEXT NOT NULL, team TEXT NOT NULL, channel TEXT NOT NULL, PRIMARY KEY(platform,team,channel))`,
    "CREATE TABLE IF NOT EXISTS knowledge_flow_settings(name TEXT PRIMARY KEY, value TEXT NOT NULL)",
  ]));
  let watched = new Set<string>();
  let auto = false;
  const list = async (): Promise<WatchTarget[]> => {
    await ensure();
    return db.query<WatchTarget>("SELECT platform,team,channel FROM knowledge_flow_channels ORDER BY platform,team,channel");
  };
  const refresh = orderedRefresh(async () => {
    const targets = await list();
    const setting = await queryOne<{ value: string }>(db, "SELECT value FROM knowledge_flow_settings WHERE name='auto_receive'");
    return { targets, auto: setting?.value === "1" };
  }, (value) => {
    watched = new Set(value.targets.map((t) => key(t.platform, t.team, t.channel)));
    auto = value.auto;
  });
  const ready = settledReady(refresh());
  return {
    /** 起動時の読み取り。 */
    ready,
    refresh,
    has(platform: WatchTarget["platform"], team: string, channel: string): boolean { return watched.has(key(platform, team, channel)); },
    /** 監視チャンネルの投稿を自動で受け付けるか。 既定はオフ (spec/feature/slack-knowledge-flow.md KF-10)。 */
    autoReceive(): boolean { return auto; },
    async setAutoReceive(enabled: boolean): Promise<void> {
      await ensure();
      await db.exec("INSERT INTO knowledge_flow_settings(name,value) VALUES ('auto_receive',?) ON CONFLICT(name) DO UPDATE SET value=excluded.value",
        [enabled ? "1" : "0"]);
      await refresh();
    },
    list,
    async change(target: WatchTarget, enabled: boolean): Promise<void> {
      await ensure();
      const sql = enabled ? "INSERT INTO knowledge_flow_channels (platform,team,channel) VALUES (?,?,?) ON CONFLICT DO NOTHING" : "DELETE FROM knowledge_flow_channels WHERE platform=? AND team=? AND channel=?";
      await db.exec(sql, [target.platform, target.team, target.channel]);
      await refresh();
    },
    /** 別のプロセスの書き込みを拾う定期の読み直し。 返す関数で止める (走っている回を待つ)。 */
    startRefresh(warn: (message: string) => void, intervalMs = WATCHED_CHANNELS_REFRESH_MS): () => Promise<void> {
      return startSnapshotRefresh(refresh, intervalMs, warn);
    },
  };
}
export type WatchedChannels = ReturnType<typeof createWatchedChannels>;
