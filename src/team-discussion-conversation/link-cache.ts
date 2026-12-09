import { createHash } from "node:crypto";
import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import type { LinkRead } from "./evidence-policy.js";
import type { EvaluationEvidencePorts } from "./evaluation-evidence.js";

export function discussionLinkCache(db: DbQueryable): EvaluationEvidencePorts["cache"] {
  async function read(teamId: string, postId: string, target: string): Promise<LinkRead | undefined> {
    const row = await queryOne<{ status: LinkRead["status"]; value: string }>(db, `SELECT status, value FROM team_discussion_link_cache
    WHERE team_id=? AND message_id=? AND url_hash=?`, [teamId, postId, urlHash(target)]);
    if (!row) return;
    return row.status === "read" ? { status: "read", text: row.value } : { status: "unverified", reason: row.value };
  }

  return {
    get: read,
    async put(teamId, postId, target, result) {
      const inserted = await db.exec(`INSERT INTO team_discussion_link_cache(team_id, message_id, url_hash, status, value)
    VALUES(?,?,?,?,?) ON CONFLICT(team_id, message_id, url_hash) DO NOTHING`, [teamId, postId, urlHash(target), result.status,
        result.status === "read" ? result.text : result.reason]);
      return inserted.changes ? result : await read(teamId, postId, target) ?? result;
    },
  };
}

function urlHash(url: string): string {
  return createHash("sha256").update(url, "utf8").digest("hex");
}
