/**
 * `/v1/admin/settings` — 設定レジストリの読み書き API (W5-2)。
 *
 * GET はセクション分けした全項目 (現在値 + 出所)、 PUT はキー単位の更新。
 * secret は **値を返さず** `set: true|false` だけを返す (redaction は resolve 層で行う)。
 *
 * 受け付けられない更新は黙って無視せず 400 で理由を返す。 「保存したのに効かない」 を作らない。
 *
 * PUT は管理トークンで行為者を確かめてから受ける (authorizeWrite、 api/admin-actor-guard.ts)。
 * AI セッションも同じ loopback の口を呼べるため、 loopback であることは本人の証明にならない
 * (設計 v0.3 第 1 部 §6「設定と名簿の更新に行為者の確認を入れる」)。
 */

import { Hono } from "hono";
import { z } from "zod";
import {
  persistSettingUpdate,
  prepareSettingUpdate,
  requiresEncryption,
  type PreparedSettingUpdate,
  type SettingUpdateError,
  type SettingsDbWriter,
} from "../config/settings/apply.js";
import { listSettingsBySection } from "../config/settings/registry.js";
import type { SettingsDbReader } from "../config/settings/resolve.js";
import type { AdminActorGuard } from "./admin-actor-guard.js";
import { separateAccountKeyPresenceEnv } from "../rules/separate-account-key.js";

/** 設定の解決に使う env。 起動時に env から外した別アカウントのキーは「設定済みか」だけを重ねる。 */
function settingsEnv(): NodeJS.ProcessEnv {
  return { ...process.env, ...separateAccountKeyPresenceEnv() };
}

export interface SettingsApiDeps {
  reader: SettingsDbReader;
  writer: SettingsDbWriter;
  /**
   * 変更を即座に効かせたい消費者へ通知する (購読の張り替え等)。 省略可。
   * Promise を返したら、 応答の前に済むのを待つ (応答を受けた側が反映後の値を読めるように)。
   */
  onChanged?: (keys: string[]) => void | Promise<void>;
  /** 更新 (PUT) の前に行為者を確かめる。 必須 (付け忘れで素通りにしない)。 */
  authorizeWrite: AdminActorGuard;
}

const UpdateSchema = z.object({
  updates: z.record(z.unknown()).refine((value) => Object.keys(value).length > 0, {
    message: "updates must not be empty",
  }),
});

export function settingsRouter(deps: SettingsApiDeps): Hono {
  const app = new Hono();

  app.get("/", (c) => c.json({ sections: listSettingsBySection(deps.reader, settingsEnv()) }));

  app.put("/", deps.authorizeWrite, async (c) => {
    const body = await c.req.json().catch(() => null);
    const parsed = UpdateSchema.safeParse(body);
    if (!parsed.success) {
      return c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400);
    }

    // 1 件でも受け付けられない更新があれば**何も書かずに**返す。 部分適用は
    // 「どこまで保存されたか分からない」 状態を作るため採らない。
    const entries = Object.entries(parsed.data.updates);
    const prepared: PreparedSettingUpdate[] = [];
    const rejected: SettingUpdateError[] = [];
    for (const [key, value] of entries) {
      const result = prepareSettingUpdate(key, value);
      if (!result.ok) {
        rejected.push(result.error);
        continue;
      }
      const unavailable = deps.writer.checkWritable(result.update.target, requiresEncryption(result.update));
      if (unavailable) {
        rejected.push({ code: "backend_unavailable", key, detail: unavailable });
        continue;
      }
      prepared.push(result.update);
    }
    if (rejected.length > 0) return c.json({ error: "rejected", rejected }, 400);

    try {
      await deps.writer.transaction(async (ops) => {
        for (const update of prepared) await persistSettingUpdate(update, ops);
      });
    } catch {
      // DB 例外の詳細にはローカルパス等が含まれ得るため API へは出さない。
      return c.json({ error: "persistence_failed" }, 503);
    }
    await deps.onChanged?.(entries.map(([key]) => key));
    return c.json({ ok: true, sections: listSettingsBySection(deps.reader, settingsEnv()) });
  });

  return app;
}
