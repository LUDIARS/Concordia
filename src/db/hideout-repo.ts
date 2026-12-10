import { queryOne } from "./port/db-port.js";
import { orderedRefresh, settledReady, startSnapshotRefresh } from "./port/ordered-snapshot.js";
import type { DbQueryable } from "./port/types.js";
import type { Hideout, HideoutOperation, HideoutUpdate, HideoutViewer } from "../consultation/hideout/policy.js";

interface HideoutRow {
  id: string;
  guild_id: string;
  requester_id: string;
  channel_id: string | null;
  status: Hideout["status"];
  viewers_json: string;
  pending_json: string | null;
}

function read(row: HideoutRow): Hideout {
  return {
    id: row.id, guildId: row.guild_id, requesterId: row.requester_id, channelId: row.channel_id,
    status: row.status, viewers: JSON.parse(row.viewers_json) as HideoutViewer[],
    pending: row.pending_json ? JSON.parse(row.pending_json) as HideoutOperation : null,
  };
}

/** 隠れ家の部屋の写しを読み直す既定の間隔。 */
export const HIDEOUT_SNAPSHOT_REFRESH_MS = 5_000;

const key = (guildId: string, id: string) => `${guildId}\u0000${id}`;

/**
 * 隠れ家の部屋の表 (hideouts)。
 *
 * Discord の受信の振り分けは、 本文を読む前に隠れ家の部屋かを同期で決める (`isChannel`)。 その判定は部屋の
 * チャンネルと、 チャンネルがまだ無い部屋の依頼の ID を読み直した写しから答える (spec/design/db-port.md §13.2)。
 * 写しは作ったときに読み (`ready`)、 自分の書き込み (作成・チャンネルの割り当て) の後に当て、 別のプロセスの
 * 書き込みは `startRefresh` の間隔で拾う。 部屋は消さないので写しへは足すだけで、 部屋を取りこぼすのは
 * 別のプロセスが作った直後の間隔の間だけ。
 */
export class HideoutRepo {
  private readonly channels = new Set<string>();
  private readonly unbound = new Set<string>();
  /** チャンネルを割り当てた部屋 (古い読み直しが未割り当てへ戻さないため)。 */
  private readonly boundIds = new Set<string>();
  readonly ready: Promise<void>;
  readonly refresh: () => Promise<void>;

  constructor(private readonly db: DbQueryable) {
    this.refresh = orderedRefresh(
      () => this.db.query<{ guild_id: string; id: string; channel_id: string | null }>("SELECT guild_id, id, channel_id FROM hideouts"),
      // 部屋は消さないので写しへは足すだけにする。 読み直しの読み取りより後の自分の書き込み (作成・割り当て) を、
      // その読み直しの結果で消さないため。
      (rows) => {
        for (const row of rows) {
          if (row.channel_id) {
            this.channels.add(key(row.guild_id, row.channel_id));
            this.boundIds.add(key(row.guild_id, row.id));
            this.unbound.delete(key(row.guild_id, row.id));
          } else if (!this.boundIds.has(key(row.guild_id, row.id))) {
            this.unbound.add(key(row.guild_id, row.id));
          }
        }
      },
    );
    this.ready = settledReady(this.refresh());
  }

  /** 別のプロセスの書き込みを拾う定期の読み直し。 返す関数で止める (走っている回を待つ)。 */
  startRefresh(warn: (message: string) => void, intervalMs = HIDEOUT_SNAPSHOT_REFRESH_MS): () => Promise<void> {
    return startSnapshotRefresh(this.refresh, intervalMs, warn);
  }

  async create(input: Pick<Hideout, "id" | "guildId" | "requesterId" | "viewers">): Promise<boolean> {
    const created = (await this.db.exec(`INSERT INTO hideouts (id, guild_id, requester_id, status, viewers_json)
      VALUES (?, ?, ?, 'provisioning', ?) ON CONFLICT(id) DO NOTHING`,
    [input.id, input.guildId, input.requesterId, JSON.stringify(input.viewers)])).changes === 1;
    if (created) this.unbound.add(key(input.guildId, input.id));
    return created;
  }

  async find(id: string): Promise<Hideout | null> {
    const row = await queryOne<HideoutRow>(this.db, "SELECT * FROM hideouts WHERE id = ?", [id]);
    return row ? read(row) : null;
  }

  async findByChannel(guildId: string, channelId: string): Promise<Hideout | null> {
    const row = await queryOne<HideoutRow>(this.db, "SELECT * FROM hideouts WHERE guild_id = ? AND channel_id = ?", [guildId, channelId]);
    return row ? read(row) : null;
  }

  /** 写しで答える (同期)。 部屋のチャンネルか、 チャンネルがまだ無い部屋の依頼の ID か。 */
  isChannel(guildId: string, channelId: string, requestId: string | null): boolean {
    return this.channels.has(key(guildId, channelId)) || (requestId !== null && this.unbound.has(key(guildId, requestId)));
  }

  async needsRecovery(guildId: string): Promise<Hideout[]> {
    const rows = await this.db.query<HideoutRow>("SELECT * FROM hideouts WHERE guild_id = ? AND (status = 'provisioning' OR pending_json IS NOT NULL)", [guildId]);
    return rows.map(read);
  }

  async bindChannel(id: string, channelId: string): Promise<void> {
    const bound = await queryOne<{ guild_id: string }>(this.db,
      "UPDATE hideouts SET channel_id = ? WHERE id = ? AND status = 'provisioning' AND channel_id IS NULL RETURNING guild_id",
      [channelId, id]);
    if (!bound) return;
    this.channels.add(key(bound.guild_id, channelId));
    this.boundIds.add(key(bound.guild_id, id));
    this.unbound.delete(key(bound.guild_id, id));
  }

  async open(id: string, messageId: string): Promise<void> {
    await this.db.exec("UPDATE hideouts SET status = 'open', initial_message_id = ? WHERE id = ? AND status = 'provisioning'", [messageId, id]);
  }

  async beginOperation(id: string, operation: HideoutOperation): Promise<boolean> {
    return (await this.db.exec("UPDATE hideouts SET pending_json = ? WHERE id = ? AND status = 'open' AND pending_json IS NULL",
      [JSON.stringify(operation), id])).changes === 1;
  }

  async finishOperation(id: string, operation: HideoutOperation, next: HideoutUpdate): Promise<void> {
    await this.db.exec("UPDATE hideouts SET status = ?, viewers_json = ?, pending_json = NULL WHERE id = ? AND pending_json = ?",
      [next.status, JSON.stringify(next.viewers), id, JSON.stringify(operation)]);
  }
}
