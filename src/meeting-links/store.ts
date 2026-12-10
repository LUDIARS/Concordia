import { createHash, randomBytes } from "node:crypto";
import { queryOne } from "../db/port/db-port.js";
import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import { validMeetingIdentity, canIssueMeetingLink, MEETING_LINK_LIFETIME_MS, type MeetingLinkIdentity } from "./policy.js";
export type { MeetingLinkIdentity } from "./policy.js";
export { MEETING_LINK_LIFETIME_MS } from "./policy.js";
interface StoredLink { identity_json: string; expires_at: number }
const digest = (code: string): string => createHash("sha256").update(code).digest("hex");

/** The database makes one-time redemption atomic across the backend and standalone chat worker. */
export class MeetingLinkStore {
  private readonly ensure: () => Promise<void>;

  constructor(private readonly db: DbPort, private readonly now: () => number = Date.now) {
    this.ensure = lazySchema(db, (d) => execStatements(d, [
      `CREATE TABLE IF NOT EXISTS discord_meeting_handoff (
      token_hash TEXT PRIMARY KEY, identity_json TEXT NOT NULL,
      guild_id TEXT NOT NULL, user_id TEXT NOT NULL, meeting_id TEXT NOT NULL,
      created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL
    )`,
      "CREATE INDEX IF NOT EXISTS discord_meeting_handoff_expiry ON discord_meeting_handoff(expires_at)",
      "CREATE INDEX IF NOT EXISTS discord_meeting_handoff_member ON discord_meeting_handoff(guild_id,user_id,created_at)",
    ]));
  }
  async issue(identity: MeetingLinkIdentity): Promise<string> {
    if (!validMeetingIdentity(identity)) {
      throw new Error("Invalid meeting link identity");
    }
    await this.ensure();
    // 期限切れの掃除・発行数の確かめ・発行を 1 つの書き込みのトランザクションで行う (同時の発行で上限を越えない)。
    return this.db.transaction(async (tx) => {
      const now = this.now();
      await tx.exec("DELETE FROM discord_meeting_handoff WHERE expires_at<=?", [now]);
      const active = (await queryOne<{ count: number }>(tx, "SELECT COUNT(*) AS count FROM discord_meeting_handoff"))!;
      const recent = (await queryOne<{ count: number }>(tx, "SELECT COUNT(*) AS count FROM discord_meeting_handoff WHERE guild_id=? AND user_id=? AND created_at>?",
        [identity.guildId, identity.discordUserId, now - 60000]))!;
      if (!canIssueMeetingLink(active.count, recent.count)) throw new Error("Meeting link issuance limit reached; retry later");
      const code = randomBytes(32).toString("base64url");
      await tx.exec("INSERT INTO discord_meeting_handoff (token_hash,identity_json,guild_id,user_id,meeting_id,created_at,expires_at) VALUES(?,?,?,?,?,?,?)",
        [digest(code), JSON.stringify(identity), identity.guildId, identity.discordUserId, identity.meetingId, now, now + MEETING_LINK_LIFETIME_MS]);
      return code;
    }, { mode: "write" });
  }
  async peek(code: string, meetingId: string, audience: string): Promise<MeetingLinkIdentity | null> {
    await this.ensure();
    return this.peekOn(this.db, code, meetingId, audience);
  }
  async consume(code: string, meetingId: string, audience: string): Promise<MeetingLinkIdentity | null> {
    await this.ensure();
    return this.db.transaction(async (tx) => {
      const identity = await this.peekOn(tx, code, meetingId, audience);
      if (!identity) return null;
      const result = await tx.exec("DELETE FROM discord_meeting_handoff WHERE token_hash=? AND expires_at>?", [digest(code), this.now()]);
      return result.changes === 1 ? identity : null;
    }, { mode: "write" });
  }
  private async peekOn(db: DbQueryable, code: string, meetingId: string, audience: string): Promise<MeetingLinkIdentity | null> {
    if (!/^[A-Za-z0-9_-]{43}$/.test(code)) return null;
    const row = await queryOne<StoredLink>(db, "SELECT identity_json,expires_at FROM discord_meeting_handoff WHERE token_hash=? AND expires_at>?",
      [digest(code), this.now()]);
    if (!row) return null;
    const identity = JSON.parse(row.identity_json) as MeetingLinkIdentity;
    return identity.meetingId === meetingId && identity.audience === audience ? identity : null;
  }
}
