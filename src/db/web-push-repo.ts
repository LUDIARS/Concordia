import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";

export interface WebPushSubscriptionRow {
  endpoint: string;
  client_id: string;
  p256dh: string;
  auth: string;
  fail_count: number;
}

/** @implements spec/feature/session-message-webui-chat.md §1.4 */
export class WebPushRepo {
  constructor(private readonly db: DbQueryable) {}

  async getConfig(key: string): Promise<string | null> {
    return (await queryOne<{ value: string }>(this.db, "SELECT value FROM web_push_config WHERE key = ?", [key]))?.value ?? null;
  }

  async setConfig(key: string, value: string): Promise<void> {
    await this.db.exec("INSERT INTO web_push_config(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value", [key, value]);
  }

  async upsert(input: Omit<WebPushSubscriptionRow, "fail_count">, now: number): Promise<void> {
    await this.db.exec(`INSERT INTO web_push_subscriptions(endpoint, client_id, p256dh, auth, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?)
      ON CONFLICT(endpoint) DO UPDATE SET client_id=excluded.client_id, p256dh=excluded.p256dh,
        auth=excluded.auth, updated_at=excluded.updated_at, fail_count=0, disabled_at=NULL`, [input.endpoint, input.client_id, input.p256dh, input.auth, now, now]);
  }

  async listActive(): Promise<WebPushSubscriptionRow[]> {
    return await this.db.query<WebPushSubscriptionRow>("SELECT endpoint, client_id, p256dh, auth, fail_count FROM web_push_subscriptions WHERE disabled_at IS NULL");
  }

  async delete(endpoint: string, clientId?: string): Promise<void> {
    if (clientId === undefined) {
      await this.db.exec("DELETE FROM web_push_subscriptions WHERE endpoint = ?", [endpoint]);
      return;
    }
    await this.db.exec("DELETE FROM web_push_subscriptions WHERE endpoint = ? AND client_id = ?", [endpoint, clientId]);
  }

  async recordSuccess(endpoint: string): Promise<void> {
    await this.db.exec("UPDATE web_push_subscriptions SET fail_count = 0 WHERE endpoint = ? AND fail_count <> 0", [endpoint]);
  }

  async recordFailure(endpoint: string, now: number): Promise<void> {
    await this.db.exec("UPDATE web_push_subscriptions SET fail_count = fail_count + 1, updated_at = ?, disabled_at = CASE WHEN fail_count + 1 >= 5 THEN ? ELSE disabled_at END WHERE endpoint = ?", [now, now, endpoint]);
  }
}
