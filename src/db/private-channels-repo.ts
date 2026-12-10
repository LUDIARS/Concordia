/**
 * 報告用のプライベートチャンネル (private_channels) の repository。 保存と照会だけを持つ
 * (spec/feature/private-channels.md §5)。 受付の判断は src/platform/private-channel-request.ts、
 * Discord での作成は src/discord/private-channel-provisioner.ts。
 *
 * @implements SPEC-PRIVCH-API
 * @implements SPEC-PRIVCH-PROVISION
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";

export type PrivateChannelStatus = "pending" | "ready" | "failed";

export interface PrivateChannelRow {
  id: string;
  request_key: string | null;
  name: string;
  viewer_user_ids: string;
  initial_text: string | null;
  initial_message_id: string | null;
  guild_id: string | null;
  channel_id: string | null;
  status: PrivateChannelStatus;
  error: string | null;
  created_by_session_id: string | null;
  created_at: number;
  updated_at: number;
}

export interface PrivateChannelCreateInput {
  request_key: string | null;
  name: string;
  viewer_user_ids: readonly string[];
  initial_text: string | null;
  created_by_session_id: string | null;
}

export class PrivateChannelsRepo {
  constructor(private readonly db: DbQueryable) {}

  async create(input: PrivateChannelCreateInput, now: number = Date.now()): Promise<PrivateChannelRow> {
    const id = `prc_${randomUUID().replace(/-/g, "")}`;
    await this.db.exec(`
      INSERT INTO private_channels(id, request_key, name, viewer_user_ids, initial_text, initial_message_id, guild_id,
        channel_id, status, error, created_by_session_id, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, NULL, NULL, NULL, 'pending', NULL, ?, ?, ?)
    `, [id, input.request_key, input.name, JSON.stringify([...input.viewer_user_ids]), input.initial_text,
      input.created_by_session_id, now, now]);
    return (await this.find(id))!;
  }

  async find(id: string): Promise<PrivateChannelRow | null> {
    return (await queryOne<PrivateChannelRow>(this.db, "SELECT * FROM private_channels WHERE id = ?", [id])) ?? null;
  }

  async findByKey(key: string): Promise<PrivateChannelRow | null> {
    return (await queryOne<PrivateChannelRow>(this.db, "SELECT * FROM private_channels WHERE request_key = ?", [key]))
      ?? null;
  }

  /** egress の送信先判定 (CC-PRIVCH-INV-03)。 ready のチャンネルだけ。 */
  async isReadyChannel(channelId: string): Promise<boolean> {
    return (await queryOne(this.db, "SELECT 1 FROM private_channels WHERE channel_id = ? AND status = 'ready'", [channelId])) !== null;
  }

  async listPending(): Promise<PrivateChannelRow[]> {
    return await this.db.query<PrivateChannelRow>("SELECT * FROM private_channels WHERE status = 'pending' ORDER BY created_at, id");
  }

  /** 作成できたチャンネルを記録する (以後は作り直さない)。 */
  async recordChannel(id: string, input: { guild_id: string; channel_id: string }, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_channels SET guild_id = ?, channel_id = ?, updated_at = ? WHERE id = ?", [input.guild_id, input.channel_id, now, id]);
  }

  async recordInitialMessage(id: string, messageId: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_channels SET initial_message_id = ?, updated_at = ? WHERE id = ?", [messageId, now, id]);
  }

  async markReady(id: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_channels SET status = 'ready', error = NULL, updated_at = ? WHERE id = ? AND status = 'pending'", [now, id]);
  }

  async markFailed(id: string, error: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_channels SET status = 'failed', error = ?, updated_at = ? WHERE id = ? AND status = 'pending'", [error, now, id]);
  }
}

export function viewerIdsOf(row: Pick<PrivateChannelRow, "viewer_user_ids">): string[] {
  try {
    const parsed: unknown = JSON.parse(row.viewer_user_ids);
    return Array.isArray(parsed) ? parsed.filter((id): id is string => typeof id === "string") : [];
  } catch {
    // 自分で書いた JSON なので壊れていることは想定しない。 閲覧者なしとして扱い、 作成側で failed にする。
    return [];
  }
}
