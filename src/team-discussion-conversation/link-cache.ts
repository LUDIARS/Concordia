import { createHash } from "node:crypto";
import type { Database } from "better-sqlite3";
import type { LinkRead } from "./evidence-policy.js";
import type { EvaluationEvidencePorts } from "./evaluation-evidence.js";

export function discussionLinkCache(db: Database): EvaluationEvidencePorts["cache"] {
  const get = db.prepare(`SELECT status, value FROM team_discussion_link_cache
    WHERE team_id=? AND message_id=? AND url_hash=?`);
  const put = db.prepare(`INSERT INTO team_discussion_link_cache(team_id, message_id, url_hash, status, value)
    VALUES(?,?,?,?,?) ON CONFLICT(team_id, message_id, url_hash) DO NOTHING`);

  function read(teamId: string, postId: string, target: string): LinkRead | undefined {
    const row = get.get(teamId, postId, urlHash(target)) as { status: LinkRead["status"]; value: string } | undefined;
    if (!row) return;
    return row.status === "read" ? { status: "read", text: row.value } : { status: "unverified", reason: row.value };
  }

  return {
    get: read,
    put(teamId, postId, target, result) {
      const inserted = put.run(teamId, postId, urlHash(target), result.status,
        result.status === "read" ? result.text : result.reason);
      return inserted.changes ? result : read(teamId, postId, target) ?? result;
    },
  };
}

function urlHash(url: string): string {
  return createHash("sha256").update(url, "utf8").digest("hex");
}
