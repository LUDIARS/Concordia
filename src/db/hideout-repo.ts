import type Database from "better-sqlite3";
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

export class HideoutRepo {
  constructor(private readonly db: Database.Database) {}

  create(input: Pick<Hideout, "id" | "guildId" | "requesterId" | "viewers">): boolean {
    return this.db.prepare(`INSERT INTO hideouts (id, guild_id, requester_id, status, viewers_json)
      VALUES (?, ?, ?, 'provisioning', ?) ON CONFLICT(id) DO NOTHING`)
      .run(input.id, input.guildId, input.requesterId, JSON.stringify(input.viewers)).changes === 1;
  }

  find(id: string): Hideout | null {
    const row = this.db.prepare("SELECT * FROM hideouts WHERE id = ?").get(id) as HideoutRow | undefined;
    return row ? read(row) : null;
  }

  findByChannel(guildId: string, channelId: string): Hideout | null {
    const row = this.db.prepare("SELECT * FROM hideouts WHERE guild_id = ? AND channel_id = ?")
      .get(guildId, channelId) as HideoutRow | undefined;
    return row ? read(row) : null;
  }

  isChannel(guildId: string, channelId: string, requestId: string | null): boolean {
    return this.db.prepare(`SELECT 1 FROM hideouts WHERE guild_id = ?
      AND (channel_id = ? OR (id = ? AND channel_id IS NULL))`).get(guildId, channelId, requestId) !== undefined;
  }

  needsRecovery(guildId: string): Hideout[] {
    const rows = this.db.prepare("SELECT * FROM hideouts WHERE guild_id = ? AND (status = 'provisioning' OR pending_json IS NOT NULL)")
      .all(guildId) as HideoutRow[];
    return rows.map(read);
  }

  bindChannel(id: string, channelId: string): void {
    this.db.prepare("UPDATE hideouts SET channel_id = ? WHERE id = ? AND status = 'provisioning' AND channel_id IS NULL")
      .run(channelId, id);
  }

  open(id: string, messageId: string): void {
    this.db.prepare("UPDATE hideouts SET status = 'open', initial_message_id = ? WHERE id = ? AND status = 'provisioning'")
      .run(messageId, id);
  }

  beginOperation(id: string, operation: HideoutOperation): boolean {
    return this.db.prepare("UPDATE hideouts SET pending_json = ? WHERE id = ? AND status = 'open' AND pending_json IS NULL")
      .run(JSON.stringify(operation), id).changes === 1;
  }

  finishOperation(id: string, operation: HideoutOperation, next: HideoutUpdate): void {
    this.db.prepare(`UPDATE hideouts SET status = ?, viewers_json = ?, pending_json = NULL WHERE id = ? AND pending_json = ?`)
      .run(next.status, JSON.stringify(next.viewers), id, JSON.stringify(operation));
  }
}
