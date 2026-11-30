import type { Database } from "better-sqlite3";
import type { DiscussionScope } from "./repository.js";

type Range = DiscussionScope & { day: string; through: string };
type PartKey = Range & { part: number; noticeId: string };
interface DailyPart {
  generation: number;
  startedAt: number;
  messageId: string | null;
}

export class DiscussionDailyRepository {
  constructor(private readonly db: Database, private readonly guild: string) {}

  hasDifferentRange(range: Range): boolean {
    return Boolean(this.db.prepare(`
      SELECT 1 FROM team_discussion_daily_ranges
      WHERE guild_id=@guild AND team_id=@teamId AND channel_id=@channelId AND day=@day AND through_id<>@through
    `).get({ ...range, guild: this.guild }));
  }

  accumulate(range: Range, delta: string): string {
    const key = { ...range, guild: this.guild, delta };
    this.db.prepare(`
      INSERT INTO team_discussion_daily_ranges VALUES (@guild,@teamId,@channelId,@day,@through,@delta)
      ON CONFLICT DO NOTHING
    `).run(key);
    const rows = this.db.prepare(`
      SELECT delta FROM team_discussion_daily_ranges
      WHERE guild_id=@guild AND team_id=@teamId AND channel_id=@channelId AND day=@day
        AND (length(through_id), through_id) <= (length(@through), @through)
      ORDER BY length(through_id), through_id
    `).all(key) as { delta: string }[];
    return rows.map(row => row.delta).join("\n\n");
  }

  discard(range: Range): void {
    this.db.prepare(`
      DELETE FROM team_discussion_daily_ranges
      WHERE guild_id=@guild AND team_id=@teamId AND channel_id=@channelId AND day=@day AND through_id=@through
    `).run({ ...range, guild: this.guild });
  }

  part(part: PartKey): DailyPart | undefined {
    return this.db.prepare(`
      SELECT generation, started_at AS startedAt, message_id AS messageId FROM team_discussion_daily_parts
      WHERE guild_id=@guild AND team_id=@teamId AND channel_id=@channelId AND day=@day
        AND part=@part AND notice_id=@noticeId
    `).get({ ...part, guild: this.guild }) as DailyPart | undefined;
  }

  begin(part: PartKey, previous: DailyPart | undefined, startedAt: number): DailyPart {
    const generation = previous ? previous.generation + 1 : 0;
    this.db.prepare(`
      INSERT INTO team_discussion_daily_parts VALUES (@guild,@teamId,@channelId,@day,@part,@noticeId,@generation,@startedAt,NULL)
      ON CONFLICT DO UPDATE SET generation=excluded.generation, started_at=excluded.started_at, message_id=NULL
    `).run({ ...part, guild: this.guild, generation, startedAt });
    return { generation, startedAt, messageId: null };
  }

  receive(part: PartKey, generation: number, messageId: string): void {
    const result = this.db.prepare(`
      UPDATE team_discussion_daily_parts SET message_id=@messageId
      WHERE guild_id=@guild AND team_id=@teamId AND channel_id=@channelId AND day=@day
        AND part=@part AND notice_id=@noticeId AND generation=@generation
    `).run({ ...part, guild: this.guild, generation, messageId });
    if (result.changes !== 1) throw new Error("Daily discussion part changed before receipt");
  }
}
