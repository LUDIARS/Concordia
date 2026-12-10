import { queryOne } from "../db/port/db-port.js";
import { argsOf } from "../db/port/named-args.js";
import type { DbQueryable } from "../db/port/types.js";
import type { DiscussionScope } from "./repository.js";

type Range = DiscussionScope & { day: string; through: string };
type PartKey = Range & { part: number; noticeId: string };
interface DailyPart {
  generation: number;
  startedAt: number;
  messageId: string | null;
}

export class DiscussionDailyRepository {
  constructor(private readonly db: DbQueryable, private readonly guild: string) {}

  async accumulate(range: Range, delta: string): Promise<string> {
    const key = { ...range, guild: this.guild, delta };
    await this.db.exec(`
      INSERT INTO team_discussion_daily_ranges (guild_id,team_id,channel_id,day,through_id,delta) VALUES (?,?,?,?,?,?)
      ON CONFLICT DO NOTHING
    `, argsOf(key, "guild", "teamId", "channelId", "day", "through", "delta"));
    const rows = (await this.db.query(`
      SELECT delta FROM team_discussion_daily_ranges
      WHERE guild_id=? AND team_id=? AND channel_id=? AND day=?
        AND (length(through_id), through_id) <= (length(CAST(? AS TEXT)), ?)
      ORDER BY length(through_id), through_id
    `, argsOf(key, "guild", "teamId", "channelId", "day", "through", "through"))) as { delta: string }[];
    return rows.map(row => row.delta).join("\n\n");
  }

  async discard(range: Range): Promise<void> {
    await this.db.exec(`
      DELETE FROM team_discussion_daily_ranges
      WHERE guild_id=? AND team_id=? AND channel_id=? AND day=? AND through_id=?
    `, argsOf({ ...range, guild: this.guild }, "guild", "teamId", "channelId", "day", "through"));
  }

  async part(part: PartKey): Promise<DailyPart | undefined> {
    return (await queryOne<DailyPart>(this.db, `
      SELECT generation, started_at AS "startedAt", message_id AS "messageId" FROM team_discussion_daily_parts
      WHERE guild_id=? AND team_id=? AND channel_id=? AND day=?
        AND part=? AND notice_id=?
    `, argsOf({ ...part, guild: this.guild }, "guild", "teamId", "channelId", "day", "part", "noticeId"))) ?? undefined;
  }

  async begin(part: PartKey, previous: DailyPart | undefined, startedAt: number): Promise<DailyPart> {
    const generation = previous ? previous.generation + 1 : 0;
    await this.db.exec(`
      INSERT INTO team_discussion_daily_parts (guild_id,team_id,channel_id,day,part,notice_id,generation,started_at,message_id)
      VALUES (?,?,?,?,?,?,?,?,NULL)
      ON CONFLICT (guild_id,team_id,channel_id,day,part,notice_id) DO UPDATE SET generation=excluded.generation, started_at=excluded.started_at, message_id=NULL
    `, argsOf({ ...part, guild: this.guild, generation, startedAt }, "guild", "teamId", "channelId", "day", "part", "noticeId", "generation", "startedAt"));
    return { generation, startedAt, messageId: null };
  }

  async receive(part: PartKey, generation: number, messageId: string): Promise<void> {
    const result = (await this.db.exec(`
      UPDATE team_discussion_daily_parts SET message_id=?
      WHERE guild_id=? AND team_id=? AND channel_id=? AND day=?
        AND part=? AND notice_id=? AND generation=?
    `, argsOf({ ...part, guild: this.guild, generation, messageId }, "messageId", "guild", "teamId", "channelId", "day", "part", "noticeId", "generation")));
    if (result.changes !== 1) throw new Error("Daily discussion part changed before receipt");
  }
}
